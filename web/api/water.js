import { createHash, timingSafeEqual } from 'node:crypto'
import { neon } from '@neondatabase/serverless'

const eventId = /^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$/
const earliestTime = Date.UTC(2024, 0, 1) / 1000

function respond(body, status = 200) {
  return Response.json(body, { status, headers: { 'Cache-Control': 'no-store' } })
}

function authorized(request, expected) {
  const header = request.headers.get('Authorization')
  if (!expected || !header?.startsWith('Bearer ')) return false
  const digest = (value) => createHash('sha256').update(value).digest()
  return timingSafeEqual(digest(header.slice(7)), digest(expected))
}

function isId(value) {
  return typeof value === 'string' && eventId.test(value)
}

function isEvent(event, latestTime) {
  return event && isId(event.id)
    && (event.target_id === null || (isId(event.target_id) && event.target_id !== event.id))
    && (event.recorded_at === null || (
      Number.isSafeInteger(event.recorded_at)
      && event.recorded_at >= earliestTime
      && event.recorded_at <= latestTime
    ))
}

export async function POST(request) {
  if (!authorized(request, process.env.DEVICE_TOKEN)) return respond({ error: 'Åtkomst nekad.' }, 401)

  let events
  try {
    events = await request.json()
  } catch {
    return respond({ error: 'Ogiltig JSON.' }, 400)
  }
  const latestTime = Math.floor(Date.now() / 1000) + 300
  if (!Array.isArray(events) || events.length < 1 || events.length > 32
    || !events.every((event) => isEvent(event, latestTime))) {
    return respond({ error: 'Ogiltiga händelser.' }, 400)
  }

  const sql = neon(process.env.DATABASE_URL)
  await sql`
    INSERT INTO water_events (id, target_id, recorded_at)
    SELECT id, target_id, to_timestamp(recorded_at)
    FROM jsonb_to_recordset(${JSON.stringify(events)}::jsonb)
      AS event(id uuid, target_id uuid, recorded_at bigint)
    ON CONFLICT (id) DO NOTHING
  `
  return respond({ received: events.length })
}

export async function GET(request) {
  if (!authorized(request, process.env.READ_TOKEN)) return respond({ error: 'Fel läsnyckel.' }, 401)

  const sql = neon(process.env.DATABASE_URL)
  const [stats] = await sql`
    WITH active AS (
      SELECT (entry.recorded_at AT TIME ZONE 'Europe/Stockholm')::date AS day
      FROM water_events AS entry
      WHERE entry.target_id IS NULL AND NOT EXISTS (
        SELECT FROM water_events AS undo WHERE undo.target_id = entry.id
      )
    ), daily AS (
      SELECT day, count(*)::int AS liters FROM active GROUP BY day
    ), week AS (
      SELECT (now() AT TIME ZONE 'Europe/Stockholm')::date - days_ago AS day
      FROM generate_series(0, 6) AS days_ago
    )
    SELECT (
      SELECT json_agg(json_build_object('date', week.day, 'liters', coalesce(daily.liters, 0))
        ORDER BY week.day)
      FROM week LEFT JOIN daily USING (day)
    ) AS days,
    coalesce((SELECT liters FROM daily WHERE day IS NULL), 0) AS undated
  `
  return respond(stats)
}
