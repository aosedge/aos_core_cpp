BEGIN TRANSACTION;

ALTER TABLE instancenetwork DROP COLUMN hostIfName;

UPDATE SchemaVersion SET version = 4;

COMMIT;
