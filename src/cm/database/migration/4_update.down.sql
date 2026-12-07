BEGIN TRANSACTION;

ALTER TABLE imagemanager_items RENAME COLUMN persistent TO preinstalled;

UPDATE SchemaVersion SET version = 3;

COMMIT;
