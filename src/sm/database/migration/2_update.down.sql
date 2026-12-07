BEGIN TRANSACTION;

DROP TABLE IF EXISTS instancenetwork;

UPDATE SchemaVersion SET version = 1;

COMMIT;
