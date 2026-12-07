BEGIN TRANSACTION;

DROP TABLE IF EXISTS runtimeInstances;

UPDATE SchemaVersion SET version = 5;

COMMIT;
