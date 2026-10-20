# Container monitoring with conmon

The container runtime launches crun containers through [conmon][conmon], the OCI container monitor used by podman and
CRI-O. conmon stays alive next to each container for its whole lifetime and records how the container finished: its
exit code and whether it was killed by the OOM killer. SM reads this record to report the instance state and the
reason of a failure.

conmon is needed because a detached container isn't a child of SM: once the runtime that created it exits, the
container process is reparented, so SM can't `waitpid()` it and has no way to learn its exit code. conmon makes itself a
child subreaper, so the container is reparented to conmon instead, and conmon reaps it and persists the result.

[conmon]: https://github.com/containers/conmon

## Components

- [aos::sm::launcher::ContainerRuntime](../container.hpp) - the container runtime. Creates the runner and the container
  runner from the [runtime config](../config.hpp).
- [aos::sm::launcher::Runner](../runner.hpp) - [RunnerItf](../itf/runner.hpp) implementation. Tracks the started
  instances, polls their state, reports state changes and restarts failed containers according to the instance run
  parameters.
- [aos::sm::launcher::CRunRunner](../crunrunner.hpp) - [ContainerRunnerItf](../itf/containerrunner.hpp)
  implementation. Starts containers through conmon and crun, reads their state from the crun state root and the conmon
  persist dir, stops and removes them with libcrun ([libcrun.hpp](../libcrun.hpp)).
- [aos::sm::utils::SystemdConnItf](../../../../utils/itf/systemdconn.hpp) - systemd D-Bus connection. `CRunRunner` uses
  it to move each conmon into its own transient scope, see [conmon scope](#conmon-scope).

```mermaid
classDiagram
    direction TB

    class ContainerRuntime ["aos::sm::launcher::ContainerRuntime"] {
    }
    class Instance ["aos::sm::launcher::Instance"] {
    }
    class RunnerItf ["aos::sm::launcher::RunnerItf"] {
        <<interface>>
    }
    class Runner ["aos::sm::launcher::Runner"] {
    }
    class RunStatusReceiverItf ["aos::sm::launcher::RunStatusReceiverItf"] {
        <<interface>>
    }
    class ContainerRunnerItf ["aos::sm::launcher::ContainerRunnerItf"] {
        <<interface>>
        +StartContainer(instanceID)
        +GetContainerStatus(instanceID)
        +ListContainers()
        +StopContainer(instanceID)
        +RemoveContainer(instanceID)
    }
    class CRunRunner ["aos::sm::launcher::CRunRunner"] {
    }
    class SystemdConnItf ["aos::sm::utils::SystemdConnItf"] {
        <<interface>>
        +StartTransientScope(scope, timeout)
    }
    class conmon ["conmon (process)"] {
    }
    class libcrun ["libcrun"] {
    }

    ContainerRuntime --> Instance
    ContainerRuntime ..|> RunStatusReceiverItf
    Instance ..> RunnerItf
    RunnerItf <|.. Runner
    Runner ..> ContainerRunnerItf
    Runner ..> RunStatusReceiverItf
    ContainerRunnerItf <|.. CRunRunner
    CRunRunner ..> conmon : spawns
    CRunRunner ..> libcrun : start, status, kill, delete
    CRunRunner ..> SystemdConnItf : moves conmon into its scope
```

## Process model

`CRunRunner` spawns conmon, which double-forks: the process SM spawned exits right away, and the monitor keeps running
detached from SM in its own session. The monitor forks `crun create`, which creates the container and exits, leaving
the container init process to the monitor, which is a child subreaper.

```mermaid
flowchart TD
    SM["aos_sm_app"] -- "posix_spawn, waitpid" --> L["conmon (launcher)<br/>exits after fork"]
    L -- fork --> M["conmon (monitor)<br/>setsid, child subreaper"]
    M -- "fork, exec" --> C["crun create<br/>exits when the container is created"]
    C -. "container init is reparented" .-> M
    M -- "waits, reaps" --> I["container init"]
    SM -- "libcrun_container_start" --> I
```

Because the monitor is not a child of SM, SM doesn't have to reap it. Before conmon forks, SM moves it out of
`aos-sm.service`'s cgroup into its own systemd scope, so the monitor and its container outlive SM, see
[conmon scope](#conmon-scope). conmon only implements creating a container: starting it is the
caller's job, as it is for podman and CRI-O. SM starts the container in-process with `libcrun_container_start()` once
conmon has reported that it's created.

## Starting a container

```mermaid
sequenceDiagram
    participant R as Runner
    participant CR as CRunRunner
    participant SD as systemd
    participant CL as conmon (launcher)
    participant CM as conmon (monitor)
    participant crun as crun create
    participant C as container

    R ->> CR: StartContainer(instanceID)
    CR ->> CR: fail if the crun state for instanceID exists
    CR ->> CR: recreate persist dir <conmonRunDir>/<instanceID>
    CR ->> CL: ExecDetachedCommand(conmon args), _OCI_SYNCPIPE=3, _OCI_STARTPIPE=4
    CL ->> CL: block reading the start socket
    CR ->> SD: StartTransientUnit(aos-conmon-<instanceID>-<pid>.scope)
    SD ->> CL: move into the scope
    SD -->> CR: JobRemoved
    CR ->> CL: start socket: one byte
    CL ->> CM: fork
    CL ->> CL: write conmon.pid, exit(0)
    CR ->> CR: waitpid(launcher), check exit status
    CM ->> crun: fork, exec crun --root=<stateRoot> create
    crun ->> C: create, wait for start
    crun -->> CM: exit(0)
    CM ->> CM: read container.pid
    CM -->> CR: sync socket: {"data": <pid>}
    CR ->> C: libcrun_container_start
    CR -->> R: OK
    Note over CM,C: conmon waits for the container to exit
    C -->> CM: exit / signal
    CM ->> CM: write <persistDir>/exit (and oom)
    CM ->> CM: exit
```

The monitor and `crun create` are forked by a process that is already in the scope, so they never run in SM's cgroup.
If anything fails after conmon is spawned, `StartContainer` calls `RemoveContainer` to clean up whatever was created
and returns the error. It refuses to touch an instance whose crun state already exists, so the cleanup can never
destroy a running container. Only a missing crun status file counts as no state: if the status can't be read for any
other reason, e.g. a permission error or a corrupt file, `StartContainer` returns that error without starting or
cleaning up anything.

### conmon invocation

| Argument                                         | Purpose                                                        |
| ------------------------------------------------ | -------------------------------------------------------------- |
| `--api-version`                                  | Use the current sync protocol (`{"data": ...}` messages).      |
| `--cid <instanceID>`, `--cuuid <instanceID>`     | Container ID passed to crun, and the ID conmon logs with.      |
| `--runtime <crunExecutable>`                     | OCI runtime to run.                                            |
| `--runtime-arg=--root=<crunStateRoot>`           | crun global args, placed before `create`.                      |
| `--bundle <runtimeDir>/<instanceID>`             | OCI bundle prepared by the instance.                           |
| `--container-pidfile <persistDir>/container.pid` | Where crun writes the container init pid.                      |
| `--conmon-pidfile <persistDir>/conmon.pid`       | Where conmon writes the monitor pid.                           |
| `--persist-dir <persistDir>`                     | Where conmon writes the `exit` and `oom` files.                |
| `--log-path passthrough`                         | Container uses SM's stdout/stderr, see [Logging](#logging).    |
| `--syslog`                                       | conmon's own messages go to syslog, tagged `conmon`.           |

conmon is spawned with `common::utils::ExecDetachedCommand()`, which waits for the conmon launcher to exit and lets it
inherit SM's stdout/stderr. conmon gets SM's environment plus `_OCI_SYNCPIPE` and `_OCI_STARTPIPE`, without
`NOTIFY_SOCKET`, which crun would take as the container's notify socket: the container environment comes from the
bundle config. No fd of SM is inherited but the sync and start sockets.

### Start socket

conmon blocks reading the file descriptor given in `_OCI_STARTPIPE` before it forks or runs anything, so that its
parent can put it into the right cgroup first. `CRunRunner` creates a second `SOCK_SEQPACKET` socket pair and places one
end at fd 4. While conmon waits, `ExecDetachedCommand()` calls back with its pid, `CRunRunner` moves it into its scope,
then sends one byte to release it. If the move fails, conmon is killed instead, before it has started anything. The
start socket is used even when the scope is disabled, so conmon behaves the same in both cases.

### Sync socket

conmon reports the result of creating the container on the file descriptor given in `_OCI_SYNCPIPE`. `CRunRunner`
creates a `SOCK_SEQPACKET` socket pair, as podman does, and places one end at fd 3 in the spawned process, so the
monitor inherits it. Every other inheritable fd of SM is closed in the spawned process:

- `{"data": <pid>}` - the container is created, `<pid>` is its init process;
- `{"data": -1, "message": "<runtime stderr>"}` - `crun create` failed;
- EOF without a message - conmon exited before reporting anything.

conmon sends its result with a single `write()`, so the socket hands it over with a single `recv()`, with a 30 seconds
timeout. The message is parsed up to its trailing newline, or as a whole if it has none. With the passthrough log
driver crun's stderr goes straight to SM's stderr instead of conmon, so a failing `crun create` usually ends in EOF and
the `container creation failed, see conmon log for details` error. The actual reason is then in the SM journal (crun's
stderr), in syslog under the `conmon` tag, or in the audit log for SELinux denials.

## conmon scope

SM is a long-running manager whose lifecycle is separate from its containers: stopping, restarting or crashing SM must
leave them running, and their exit codes must still be recorded. The containers already get their own cgroup under
`system-aos-service.slice` through the bundle's `cgroupsPath`, and crun only runs briefly. conmon is the one long-lived
process SM starts, so it lands in `aos-sm.service`'s cgroup and would share SM's fate:

- with `KillMode=control-group`, the default, systemd sends `SIGTERM` to conmon when SM stops or crashes, and conmon
  forwards it to its container;
- with `KillMode=mixed`, conmon gets `SIGKILL` instead: the container survives, but nothing records its exit code any
  more.

`CRunRunner` therefore moves each conmon into its own transient scope, created with `StartTransientUnit` over D-Bus:

| Property      | Value                                 | Why                                                          |
| ------------- | ------------------------------------- | ------------------------------------------------------------ |
| name          | `aos-conmon-<instanceID>-<pid>.scope` | The pid avoids a clash with an old scope.                    |
| `Slice`       | `conmonSlice`                         | Groups the monitors outside `aos-sm.service`.                |
| `PIDs`        | conmon's pid                          | The process to move.                                         |
| `KillSignal`  | `SIGPIPE`                             | conmon ignores it: a scope stop doesn't reach the container. |
| `CollectMode` | `inactive-or-failed`                  | systemd removes the scope once conmon exits.                 |

`SystemdConn::StartTransientScope()` waits for the `JobRemoved` signal of the unit's job, with a 5 seconds timeout:
systemd moves the pid only when the job runs, and conmon must not fork before that. This adds about 4 ms to a container
start, almost all of it inside systemd. SM never deletes a scope itself.

If the scope can't be created, the start fails: conmon is killed while it still waits on its start socket, and the
instance is restarted according to its restart policy. A conmon left in SM's cgroup would stop its container along
with SM, unlike the other containers, see [Limitations](#limitations). An empty `conmonSlice` disables the scope.

podman ([moveConmonToCgroupAndSignal][podman-move]) and CRI-O ([MoveConmonToCgroup][crio-move]) move conmon into a
transient scope the same way before releasing it through the start pipe, and CRI-O sets `KillSignal=SIGPIPE` for the
same reason.

[podman-move]: https://github.com/containers/podman/blob/3e3bd6f8e07d6b0ad7641c044237e936208c72be/libpod/oci_conmon_linux.go#L172-L231
[crio-move]: https://github.com/cri-o/cri-o/blob/0bde5d50d2b7017cf5538922ff5f8a4f3db20f8a/internal/config/cgmgr/systemd_linux.go#L159-L250

## Persist dir

Each instance gets its own directory `<conmonRunDir>/<instanceID>`, separate from the crun state root: crun requires its
state root to contain only what crun created.

| File            | Written by | Content                                                                    |
| --------------- | ---------- | -------------------------------------------------------------------------- |
| `conmon.pid`    | conmon     | pid of the conmon monitor.                                                 |
| `container.pid` | crun       | pid of the container init process.                                         |
| `exit`          | conmon     | Container exit code: the exit status, or `128 + signal` if it was killed.  |
| `oom`           | conmon     | Empty marker, present if an OOM event happened in the container's cgroup.  |

The directory is recreated before every start, so a stale `exit` or `oom` file can't be attributed to a new run, and
removed by `RemoveContainer`. Before it's recreated, a conmon left over from a previous run is waited for or killed as
in [Stopping and removing](#stopping-and-removing): starting fails if that doesn't succeed.

## Monitoring

`Runner` polls the state of all containers once per second through `ListContainers()`. It lists the crun state root,
so containers started by a previous SM instance are seen too.

`CRunRunner` builds the status of a container from two sources:

1. crun state: the container is `active` while crun reports it running, `failed` otherwise, including when crun has
   no state for it;
2. persist dir: for a container that isn't running, the `exit` file gives `ContainerStatus::mExitCode`, and the `oom`
   file sets `ContainerStatus::mOOMKilled` if the exit code is `137` (`SIGKILL`): a container may survive an OOM
   event and exit on its own later. The exit code stays empty until conmon has reaped the container, or if conmon
   itself is gone.

`Runner` turns this into the instance run error, which is reported to CM as part of the instance status:

| Container status                         | Run error                          |
| ---------------------------------------- | ---------------------------------- |
| active                                   | none                               |
| failed, exit code `137`, `oom` present   | `container killed by OOM`          |
| failed, exit code `N != 0`               | `container exited with code N`     |
| failed, exit code `0` or no exit file    | none (the state is still `failed`) |

The exit code is also passed as the error code, which is reported to CM as the `exit_code` of the error. A state or
error change, including a change of the error message only, triggers a run status update. A failed container is then
restarted according to the instance run parameters (restart interval, start interval and start burst), see
[runner.cpp](../runner.cpp). Restarting removes the container and its persist dir, so the exit code of the previous run
is reported only until the restart.

## Stopping and removing

- `StopContainer` sends `SIGKILL` to the container with `libcrun_container_kill()`. conmon reaps it and writes `exit`
  (`137`).
- `RemoveContainer` force-deletes the crun state with `libcrun_container_delete()`, then waits for the conmon monitor to
  exit before removing the persist dir. Otherwise a conmon still finishing up could write the `exit` file of the old
  container into the persist dir of the next run of the same instance. The wait opens a pidfd for the pid from
  `conmon.pid` and polls it: if conmon hasn't exited within 5 seconds, it's killed with `SIGKILL` through the pidfd,
  then waited for up to 1 second more. A process only counts as this instance's conmon if its `/proc/<pid>/cmdline`
  has this instance's `--conmon-pidfile`, so a reused pid, even one taken by the conmon of another instance, is never
  waited for or killed. That check is done once, after the pidfd is opened: the pidfd pins the process, so the pid
  can't be reused between the check and the kill. If the crun state can't be deleted, or conmon's exit can't be
  confirmed, `RemoveContainer` returns the error and keeps conmon and the persist dir: the container may still be
  alive.

## Logging

conmon runs with the `passthrough` log driver: the container inherits conmon's stdin/stdout/stderr, which are SM's, so
container output goes to the SM journal. conmon doesn't copy the output and doesn't create
attach sockets or log files.

## Configuration

Keys of the container runtime `config` object in the SM config:

| Key                | Default                   | Description                                                       |
| ------------------ | ------------------------- | ----------------------------------------------------------------- |
| `crunExecutable`   | `/usr/bin/crun`           | crun binary run by conmon.                                        |
| `crunStateRoot`    | `/run/crun`               | crun state root (`--root`). Must be used by SM only.              |
| `conmonExecutable` | `/usr/bin/conmon`         | conmon binary.                                                    |
| `conmonRunDir`     | `/run/aos/conmon`         | Base directory of the per-instance persist dirs.                  |
| `conmonSlice`      | `system-aos-conmon.slice` | Slice of the [conmon scopes](#conmon-scope). Empty disables them. |
| `runtimeDir`       | `/run/aos/runtime`        | Base directory of the OCI bundles (`<runtimeDir>/<instanceID>`).  |

## Build and installation

conmon is built by the conan recipe [conan/conmon-2.1.13.py](../../../../../../conan/conmon-2.1.13.py) from its plain
Makefile, with glib linked statically, so the binary only depends on libc. seccomp notify and journald support are
disabled: they're not needed with the passthrough log driver. pkg-config only searches the files generated for the
conan dependencies, so a host libsystemd can't enable journald support. With `WITH_AOS_INSTALL`, the binary is
installed into `bin` next to crun (see [src/sm/app/CMakeLists.txt](../../../../app/CMakeLists.txt)).

## Limitations

- **SM restart** - containers and their conmon monitors outlive SM only while conmon is in its own scope. If
  `conmonSlice` is empty, conmon stays in `aos-sm.service`'s cgroup: when SM stops or crashes, systemd sends conmon
  `SIGTERM`, which conmon forwards to the container.
- **OOM after a survived OOM event** - conmon creates the `oom` marker on the first OOM event and never removes it.
  If the container survives that event, e.g. only a child process was killed, and the container is later killed by a
  `SIGKILL` from outside SM, it's reported as `container killed by OOM`. SM's own stop isn't affected: the instance
  isn't reported and its persist dir is removed. podman reports `OOMKilled` from the marker alone, without the exit
  code check.
- **Concurrent starts** - scopes are created one at a time over the shared systemd connection, so containers started at
  the same time wait for each other's scope, about 4 ms each, 5-10 ms on a single vCPU VM. systemd runs the scope jobs
  one at a time anyway: 8 parallel `systemd-run --scope` calls take about as long as 8 sequential ones there.
- **SELinux** - `crun create` creates the `exec.fifo` FIFO in the crun state root, which `crun run` never did. The
  SELinux policy must allow the crun domain (`container_engine_t`) to create FIFOs there.
- **Creation errors** - with the passthrough log driver crun's stderr isn't captured, so creation failures are
  reported with a generic error, see [Sync socket](#sync-socket).
