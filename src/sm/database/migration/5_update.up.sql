BEGIN TRANSACTION;

ALTER TABLE instancenetwork ADD COLUMN hostIfName TEXT;

UPDATE SchemaVersion SET version = 5;

COMMIT;
