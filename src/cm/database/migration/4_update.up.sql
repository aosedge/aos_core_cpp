BEGIN TRANSACTION;

ALTER TABLE imagemanager_items RENAME COLUMN preinstalled TO persistent;

UPDATE SchemaVersion SET version = 4;

COMMIT;
