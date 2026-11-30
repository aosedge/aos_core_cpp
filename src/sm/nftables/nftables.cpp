/*
 * Copyright (C) 2026 EPAM Systems, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

extern "C" {
#include <nftables/libnftables.h>
}

#include <regex>
#include <sstream>
#include <string_view>
#include <utility>

#include <core/common/tools/logger.hpp>

#include "nftables.hpp"

namespace aos::sm::nftables {

namespace {

class NFTCtxGuard {
public:
    NFTCtxGuard()
        : mCtx(nft_ctx_new(NFT_CTX_DEFAULT)) // NOSONAR cpp:S3230 - initialized with a function call
    {
        if (mCtx != nullptr) {
            if (nft_ctx_buffer_error(mCtx) != 0) {
                LOG_WRN() << "Failed to buffer nftables errors";
            }

            if (nft_ctx_buffer_output(mCtx) != 0) {
                LOG_WRN() << "Failed to buffer nftables output";
            }
            nft_ctx_output_set_flags(mCtx, nft_ctx_output_get_flags(mCtx) | NFT_CTX_OUTPUT_HANDLE);
        }
    }

    ~NFTCtxGuard()
    {
        if (mCtx != nullptr) {
            nft_ctx_free(mCtx);
        }
    }

    NFTCtxGuard(const NFTCtxGuard&)            = delete;
    NFTCtxGuard& operator=(const NFTCtxGuard&) = delete;

    nft_ctx* Get() const { return mCtx; }

    std::string ErrorBuffer() const
    {
        const char* err = mCtx != nullptr ? nft_ctx_get_error_buffer(mCtx) : nullptr;

        return err != nullptr ? std::string {err} : std::string {};
    }

    std::string OutputBuffer() const
    {
        const char* out = mCtx != nullptr ? nft_ctx_get_output_buffer(mCtx) : nullptr;

        return out != nullptr ? std::string {out} : std::string {};
    }

private:
    nft_ctx* mCtx;
};

bool IsNotFoundError(std::string_view err)
{
    return err.find("No such file or directory") != std::string_view::npos;
}

bool HasUnsafeToken(std::string_view value)
{
    return value.find_first_of(" \t\n\r;\"{}\\") != std::string_view::npos;
}

bool RuleHasUnsafeToken(const FWRule& rule)
{
    return HasUnsafeToken(rule.mSrcAddr) || HasUnsafeToken(rule.mDstAddr) || HasUnsafeToken(rule.mProto)
        || HasUnsafeToken(rule.mOIFName) || HasUnsafeToken(rule.mJumpTarget) || HasUnsafeToken(rule.mCtState);
}

void AppendRuleExpr(std::ostringstream& buf, const FWRule& rule)
{
    if (!rule.mCtState.empty()) {
        buf << " ct state " << rule.mCtState;
    }

    if (!rule.mSrcAddr.empty()) {
        buf << " ip saddr " << rule.mSrcAddr;
    }

    if (!rule.mDstAddr.empty()) {
        buf << " ip daddr " << rule.mDstAddr;
    }

    if (!rule.mProto.empty()) {
        buf << " " << rule.mProto;

        if (rule.mDstPort != 0) {
            buf << " dport " << rule.mDstPort;

            if (rule.mDstPortEnd > rule.mDstPort) {
                buf << "-" << rule.mDstPortEnd;
            }
        }
    }

    if (!rule.mOIFName.empty()) {
        buf << " oifname " << (rule.mOIFNeg ? "!= " : "") << "\"" << rule.mOIFName << "\"";
    }

    if (rule.mCounter) {
        buf << " counter";
    }

    switch (rule.mAction.GetValue()) {
    case FWActionEnum::eAccept:
        buf << " accept";
        break;

    case FWActionEnum::eDrop:
        buf << " drop";
        break;

    case FWActionEnum::eJump:
        buf << " jump " << rule.mJumpTarget;
        break;

    case FWActionEnum::eMasquerade:
        buf << " masquerade";
        break;

    case FWActionEnum::eReturn:
        buf << " return";
        break;
    }
}

void ParseProtoAndPort(const std::string& line, FWRule& rule)
{
    static const std::regex dportRe(R"((tcp|udp)\s+dport\s+(\d+)(?:-(\d+))?)");
    static const std::regex protoRe(R"(\b(tcp|udp)\b)");

    std::smatch m;

    if (std::regex_search(line, m, dportRe)) {
        rule.mProto   = m[1];
        rule.mDstPort = static_cast<uint16_t>(std::stoul(m[2]));

        if (m[3].matched) {
            rule.mDstPortEnd = static_cast<uint16_t>(std::stoul(m[3]));
        }

        return;
    }

    if (std::regex_search(line, m, protoRe)) {
        rule.mProto = m[1];
    }
}

bool ParseAction(const std::string& line, FWRule& rule)
{
    static const std::regex jumpRe(R"(\bjump\s+(\S+))");
    static const std::regex masqueradeRe(R"(\bmasquerade\b)");
    static const std::regex acceptRe(R"(\baccept\b)");
    static const std::regex dropRe(R"(\bdrop\b)");
    static const std::regex returnRe(R"(\breturn\b)");

    std::smatch m;

    if (std::regex_search(line, m, jumpRe)) {
        rule.mAction     = FWActionEnum::eJump;
        rule.mJumpTarget = m[1];

        return true;
    }

    if (std::regex_search(line, m, masqueradeRe)) {
        rule.mAction = FWActionEnum::eMasquerade;

        return true;
    }

    if (std::regex_search(line, m, acceptRe)) {
        rule.mAction = FWActionEnum::eAccept;

        return true;
    }

    if (std::regex_search(line, m, dropRe)) {
        rule.mAction = FWActionEnum::eDrop;

        return true;
    }

    if (std::regex_search(line, m, returnRe)) {
        rule.mAction = FWActionEnum::eReturn;

        return true;
    }

    return false;
}

bool ParseRuleLine(const std::string& line, FWListedRule& out)
{
    static const std::regex ctStateRe(R"(ct\s+state\s+([a-z,]+))");
    static const std::regex saddrRe(R"(ip\s+saddr\s+(\S+))");
    static const std::regex daddrRe(R"(ip\s+daddr\s+(\S+))");
    static const std::regex oifnameRe(R"rx(oifname\s+(!=\s+)?"([^"]+)")rx");
    static const std::regex counterRe(R"(counter\s+packets\s+(\d+)\s+bytes\s+(\d+))");
    static const std::regex handleRe(R"(#\s+handle\s+(\d+))");

    std::smatch m;

    if (std::regex_search(line, m, ctStateRe)) {
        out.mRule.mCtState = m[1];
    }

    if (std::regex_search(line, m, saddrRe)) {
        out.mRule.mSrcAddr = m[1];
    }

    if (std::regex_search(line, m, daddrRe)) {
        out.mRule.mDstAddr = m[1];
    }

    ParseProtoAndPort(line, out.mRule);

    if (std::regex_search(line, m, oifnameRe)) {
        out.mRule.mOIFNeg  = m[1].matched;
        out.mRule.mOIFName = m[2];
    }

    if (std::regex_search(line, m, counterRe)) {
        out.mRule.mCounter = true;
        out.mPackets       = std::stoull(m[1]);
        out.mBytes         = std::stoull(m[2]);
    }

    const auto actionFound = ParseAction(line, out.mRule);

    if (!std::regex_search(line, m, handleRe)) {
        return false;
    }

    out.mHandle = static_cast<FWRuleHandle>(std::stoull(m[1]));

    return actionFound;
}

} // namespace

/***********************************************************************************************************************
 * NFTxn
 **********************************************************************************************************************/

class NFTables::NFTxn : public FWTxnItf {
public:
    NFTxn(NFTables& parent, std::string family)
        : mParent(parent)
        , mFamily(std::move(family))
    {
    }

    void AddTable(const std::string& table) override { mBuf << "add table " << mFamily << " " << table << "\n"; }

    void DeleteTable(const std::string& table) override { mBuf << "delete table " << mFamily << " " << table << "\n"; }

    void AddBaseChain(const FWBaseChain& chain) override
    {
        mBuf << "add chain " << mFamily << " " << chain.mTable << " " << chain.mName << " { type "
             << chain.mType.ToString().CStr() << " hook " << chain.mHook.ToString().CStr() << " priority "
             << chain.mPriority << "; policy " << chain.mPolicy.ToString().CStr() << "; }\n";
    }

    void AddChain(const FWChain& chain) override
    {
        mBuf << "add chain " << mFamily << " " << chain.mTable << " " << chain.mName << "\n";
    }

    void FlushChain(const std::string& table, const std::string& chain) override
    {
        mBuf << "flush chain " << mFamily << " " << table << " " << chain << "\n";
    }

    void DeleteChain(const std::string& table, const std::string& chain) override
    {
        mBuf << "delete chain " << mFamily << " " << table << " " << chain << "\n";
    }

    Error AddRule(const std::string& table, const std::string& chain, const FWRule& rule) override
    {
        if (RuleHasUnsafeToken(rule)) {
            return AOS_ERROR_WRAP(Error(ErrorEnum::eInvalidArgument, "unsafe token in nft rule field"));
        }

        mBuf << "add rule " << mFamily << " " << table << " " << chain;

        AppendRuleExpr(mBuf, rule);

        mBuf << "\n";

        return ErrorEnum::eNone;
    }

    void DeleteRuleByHandle(const std::string& table, const std::string& chain, FWRuleHandle handle) override
    {
        mBuf << "delete rule " << mFamily << " " << table << " " << chain << " handle " << handle << "\n";
    }

    Error Commit() override
    {
        const auto cmd = mBuf.str();

        mBuf.str(std::string {});
        mBuf.clear();

        if (cmd.empty()) {
            return ErrorEnum::eNone;
        }

        return mParent.RunBuffer(cmd);
    }

    Error Commit(std::vector<FWRuleHandle>& addedHandles) override
    {
        const auto cmd = mBuf.str();

        mBuf.str(std::string {});
        mBuf.clear();

        if (cmd.empty()) {
            return ErrorEnum::eNone;
        }

        return mParent.RunBufferEcho(cmd, addedHandles);
    }

    Error Commit(std::vector<FWListedRule>& addedRules) override
    {
        const auto cmd = mBuf.str();

        mBuf.str(std::string {});
        mBuf.clear();

        if (cmd.empty()) {
            return ErrorEnum::eNone;
        }

        return mParent.RunBufferEchoRules(cmd, addedRules);
    }

private:
    NFTables&          mParent;
    std::string        mFamily;
    std::ostringstream mBuf;
};

/***********************************************************************************************************************
 * Public
 **********************************************************************************************************************/

NFTables::NFTables(std::string family)
    : mFamily(std::move(family))
{
}

std::unique_ptr<FWTxnItf> NFTables::NewTxn()
{
    return std::make_unique<NFTxn>(*this, mFamily);
}

Error NFTables::ListChainRules(const std::string& table, const std::string& chain, std::vector<FWListedRule>& out)
{
    std::ostringstream cmd;

    cmd << "list chain " << mFamily << " " << table << " " << chain;

    std::string output;

    if (auto err = RunBufferWithOutput(cmd.str(), output); !err.IsNone()) {
        return err;
    }

    std::istringstream iss(output);
    std::string        line;

    while (std::getline(iss, line)) {
        FWListedRule listed {};

        if (ParseRuleLine(line, listed)) {
            out.push_back(std::move(listed));
        }
    }

    return ErrorEnum::eNone;
}

/***********************************************************************************************************************
 * Private
 **********************************************************************************************************************/

Error NFTables::RunBuffer(const std::string& cmd)
{
    std::scoped_lock lock {mMutex};

    NFTCtxGuard ctx;
    if (ctx.Get() == nullptr) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "nft_ctx_new failed"));
    }

    if (nft_run_cmd_from_buffer(ctx.Get(), cmd.c_str()) != 0) {
        const auto errText = ctx.ErrorBuffer();

        if (IsNotFoundError(errText)) {
            return Error(ErrorEnum::eNotFound, errText.empty() ? "nftables object not found" : errText.c_str());
        }

        LOG_ERR() << "nftables command failed: " << cmd.c_str() << ", err=" << errText.c_str();

        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, errText.empty() ? "nftables command failed" : errText.c_str()));
    }

    return ErrorEnum::eNone;
}

Error NFTables::RunBufferWithOutput(const std::string& cmd, std::string& output)
{
    std::scoped_lock lock {mMutex};

    NFTCtxGuard ctx;
    if (ctx.Get() == nullptr) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "nft_ctx_new failed"));
    }

    if (nft_run_cmd_from_buffer(ctx.Get(), cmd.c_str()) != 0) {
        const auto errText = ctx.ErrorBuffer();

        if (IsNotFoundError(errText)) {
            return Error(ErrorEnum::eNotFound, errText.empty() ? "nftables object not found" : errText.c_str());
        }

        LOG_ERR() << "nftables command failed: " << cmd.c_str() << ", err=" << errText.c_str();

        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, errText.empty() ? "nftables command failed" : errText.c_str()));
    }

    output = ctx.OutputBuffer();

    return ErrorEnum::eNone;
}

Error NFTables::RunBufferEcho(const std::string& cmd, std::vector<FWRuleHandle>& handles)
{
    std::scoped_lock lock {mMutex};

    NFTCtxGuard ctx;
    if (ctx.Get() == nullptr) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "nft_ctx_new failed"));
    }

    nft_ctx_output_set_flags(ctx.Get(), nft_ctx_output_get_flags(ctx.Get()) | NFT_CTX_OUTPUT_ECHO);

    if (nft_run_cmd_from_buffer(ctx.Get(), cmd.c_str()) != 0) {
        const auto errText = ctx.ErrorBuffer();

        if (IsNotFoundError(errText)) {
            return Error(ErrorEnum::eNotFound, errText.empty() ? "nftables object not found" : errText.c_str());
        }

        LOG_ERR() << "nftables command failed" << Log::Field("cmd", cmd.c_str()) << Log::Field("err", errText.c_str());

        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, errText.empty() ? "nftables command failed" : errText.c_str()));
    }

    const auto         output = ctx.OutputBuffer();
    std::istringstream iss(output);
    std::string        line;
    const std::regex   re(R"(#\s+handle\s+(\d+))");

    while (std::getline(iss, line)) {
        std::smatch m;

        if (std::regex_search(line, m, re)) {
            handles.push_back(static_cast<FWRuleHandle>(std::stoull(m[1])));
        }
    }

    return ErrorEnum::eNone;
}

Error NFTables::RunBufferEchoRules(const std::string& cmd, std::vector<FWListedRule>& rules)
{
    std::scoped_lock lock {mMutex};

    NFTCtxGuard ctx;
    if (ctx.Get() == nullptr) {
        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, "nft_ctx_new failed"));
    }

    nft_ctx_output_set_flags(ctx.Get(), nft_ctx_output_get_flags(ctx.Get()) | NFT_CTX_OUTPUT_ECHO);

    if (nft_run_cmd_from_buffer(ctx.Get(), cmd.c_str()) != 0) {
        const auto errText = ctx.ErrorBuffer();

        if (IsNotFoundError(errText)) {
            return Error(ErrorEnum::eNotFound, errText.empty() ? "nftables object not found" : errText.c_str());
        }

        LOG_ERR() << "nftables command failed" << Log::Field("cmd", cmd.c_str()) << Log::Field("err", errText.c_str());

        return AOS_ERROR_WRAP(Error(ErrorEnum::eFailed, errText.empty() ? "nftables command failed" : errText.c_str()));
    }

    const auto         output = ctx.OutputBuffer();
    std::istringstream iss(output);
    std::string        line;

    while (std::getline(iss, line)) {
        // Only dispatch jumps and final accepts need attribution after a batch.
        if (line.find(" jump ") == std::string::npos && line.find(" accept") == std::string::npos) {
            continue;
        }

        FWListedRule listed {};

        if (ParseRuleLine(line, listed)
            && (listed.mRule.mAction == FWActionEnum::eJump || listed.mRule.mAction == FWActionEnum::eAccept)) {
            rules.push_back(std::move(listed));
        }
    }

    return ErrorEnum::eNone;
}

} // namespace aos::sm::nftables
