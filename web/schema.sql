CREATE TABLE IF NOT EXISTS water_events (
  id uuid PRIMARY KEY,
  target_id uuid,
  recorded_at timestamptz,
  CHECK (target_id IS NULL OR target_id <> id)
);

CREATE INDEX IF NOT EXISTS water_events_target_idx ON water_events (target_id);
