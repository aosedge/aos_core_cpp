BEGIN TRANSACTION;

ALTER TABLE instances RENAME COLUMN persistent TO preinstalled;
ALTER TABLE runtimeInstances RENAME COLUMN persistent TO preinstalled;
ALTER TABLE imagemanager_items RENAME COLUMN persistent TO preinstalled;

COMMIT;
