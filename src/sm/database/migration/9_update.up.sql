BEGIN TRANSACTION;

ALTER TABLE instances RENAME COLUMN preinstalled TO persistent;
ALTER TABLE runtimeInstances RENAME COLUMN preinstalled TO persistent;
ALTER TABLE imagemanager_items RENAME COLUMN preinstalled TO persistent;

UPDATE SchemaVersion SET version = 9;

COMMIT;
