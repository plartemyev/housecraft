-- housecraft — the projections of the event types that are not plain records
-- on a snapshot baseline (D52): the same statements as projections.sql, but
-- every field no event after the snapshot boundary carries keeps the value
-- the snapshot left in the state table, and the stock level starts from
-- snapshot_stock. The store selects this text once a snapshot boundary is
-- in force; before that projections.sql (faster, no baseline fallback) is
-- used. The record tables' generated projections are baseline-aware in
-- both cases.
-- (13 §5; spike 3 of 12 §13.3). The store executes this as it is: it
-- prepares each statement once and, to fold an event, runs the statements of
-- its type with ?1 the device and ?2 the sequence. The record tables have
-- their statements generated from the column bindings (gen/hc_records.sql);
-- a type listed there may be listed here too, for what else it does.
--
-- Every statement recomputes what the event touches from the whole log, so
-- the state never depends on the order events arrive in: 02 §11 falls out
-- of it (a late delta behind the newest count is stored and changes
-- nothing; a late count supersedes). Rules of the dialect, which the
-- generator checks, and prepares every statement of on the schema:
--
--   * '-- hc: objects' holds what the statements need — indexes, the
--     carriers, the views — and is run once when the store opens;
--   * '-- hc: <type> [<type>…]' holds the statements of those event types,
--     and a type is written here at most once;
--   * '-- hc: deferred <type>…' lists the types this build stores and does
--     not fold yet; comments only below it;
--   * every event type is projected, here or by the generator, or deferred.
--
-- The carriers: a view cannot take a parameter, so a statement first puts
-- the key of what the event touches into fold_key or fold_id, and the view
-- then computes over that one row.

-- hc: objects
-- the keys the hand-written statements seek with (the record keys have
-- theirs from the generator)
CREATE INDEX IF NOT EXISTS idx_event_stock_loc ON event (type, json_extract(payload, '$.kind'), COALESCE(json_extract(payload, '$.lot'), ''), json_extract(payload, '$.loc'));
CREATE INDEX IF NOT EXISTS idx_event_stock_from ON event (type, json_extract(payload, '$.kind'), COALESCE(json_extract(payload, '$.lot'), ''), json_extract(payload, '$.from'));
CREATE INDEX IF NOT EXISTS idx_event_stock_to ON event (type, json_extract(payload, '$.kind'), COALESCE(json_extract(payload, '$.lot'), ''), json_extract(payload, '$.to'));
CREATE INDEX IF NOT EXISTS idx_event_lot_of_line ON event (type, json_extract(payload, '$.lot.id'));
CREATE INDEX IF NOT EXISTS idx_event_unit_of_line ON event (type, json_extract(payload, '$.unit.id'));
CREATE INDEX IF NOT EXISTS idx_event_lot ON event (type, json_extract(payload, '$.lot'));
CREATE INDEX IF NOT EXISTS idx_event_unit ON event (type, json_extract(payload, '$.unit'));
CREATE INDEX IF NOT EXISTS idx_event_line_delivery ON event (type, json_extract(payload, '$.delivery_id'));
-- where a group ends (06 §5.1): the log's index on grp alone made the lookup
-- walk the whole group
CREATE INDEX IF NOT EXISTS idx_event_grp_order ON event (grp, hlc, dev, seq);
-- The carriers take no affinity (a BLOB column is one without): compared
-- with the expression of an index, a TEXT column makes the engine apply
-- text affinity to that expression — and seek the index by its first
-- column only, scanning every event of the type (found with the week
-- profile of the mock generator: 9 ms a delivery line instead of 0.3).
CREATE TEMP TABLE fold_key (
  kind_id BLOB NOT NULL,
  lot_id BLOB NOT NULL,
  location_id BLOB NOT NULL
);
CREATE TEMP TABLE fold_id (id BLOB NOT NULL);

-- ─────────────────────────── stock ───────────────────────────

-- the keys an event touches, one row each: every location a stock event
-- adds to or takes from (02 §6.1)
CREATE TEMP VIEW stock_touch_v AS
SELECT dev, seq, json_extract(payload, '$.kind') AS kind_id,
       COALESCE(json_extract(payload, '$.lot'), '') AS lot_id,
       json_extract(payload, '$.loc') AS location_id
  FROM event WHERE type IN ('stock.in', 'stock.out', 'stock.count')
UNION ALL
SELECT dev, seq, json_extract(payload, '$.kind'), COALESCE(json_extract(payload, '$.lot'), ''),
       json_extract(payload, '$.from') FROM event WHERE type = 'stock.move'
UNION ALL
SELECT dev, seq, json_extract(payload, '$.kind'), COALESCE(json_extract(payload, '$.lot'), ''),
       json_extract(payload, '$.to') FROM event WHERE type = 'stock.move'
UNION ALL
SELECT e.dev, e.seq, json_extract(i.value, '$.kind'),
       COALESCE(json_extract(i.value, '$.lot'), ''), json_extract(i.value, '$.loc')
  FROM event e, json_each(e.payload, '$.inputs') AS i WHERE e.type = 'stock.transform'
UNION ALL
SELECT e.dev, e.seq, json_extract(o.value, '$.kind'),
       COALESCE(json_extract(o.value, '$.lot'), ''), json_extract(o.value, '$.loc')
  FROM event e, json_each(e.payload, '$.outputs') AS o WHERE e.type = 'stock.transform';

-- the level of the key in fold_key (02 §6.2): the latest count in log
-- order, and every change recorded after it — one that no count is later
-- than. A key never counted starts from zero. The level may be negative:
-- that is a key that needs a count (02 §6.2), not an error.
-- The changes are gathered with the key's constraints written in every
-- arm of the union, where the indexes seek them: over a view of all the
-- changes the engine would scan every stock event of the log for each
-- level (found with the mock generator's week profile: 8 ms an event).
CREATE TEMP VIEW stock_level_v AS
WITH b AS MATERIALIZED (
  SELECT k.kind_id, k.lot_id, k.location_id,
         COALESCE(s.qty, 0) AS base_qty,
         s.last_count_hlc AS bh, s.last_count_dev AS bd, s.last_count_seq AS bs
    FROM fold_key AS k
    LEFT JOIN snapshot_stock s ON s.kind_id = k.kind_id
      AND s.lot_id = k.lot_id AND s.location_id = k.location_id
),
c AS MATERIALIZED (
  SELECT b.*,
         (SELECT json_array(c.hlc, c.dev, c.seq,
                            json_extract(c.payload, '$.qty'))
            FROM event c
           WHERE c.type = 'stock.count'
             AND json_extract(c.payload, '$.kind') = b.kind_id
             AND COALESCE(json_extract(c.payload, '$.lot'), '') = b.lot_id
             AND json_extract(c.payload, '$.loc') = b.location_id
           ORDER BY c.hlc DESC, c.dev DESC, c.seq DESC LIMIT 1) AS cj
    FROM b
),
l AS MATERIALIZED (
  SELECT c.kind_id, c.lot_id, c.location_id,
         CASE WHEN c.cj IS NOT NULL
                   AND (c.bh IS NULL
                        OR (json_extract(c.cj, '$[0]'), json_extract(c.cj, '$[1]'),
                            json_extract(c.cj, '$[2]')) > (c.bh, c.bd, c.bs))
              THEN json_extract(c.cj, '$[3]') ELSE c.base_qty END AS start_qty,
         CASE WHEN c.cj IS NOT NULL
                   AND (c.bh IS NULL
                        OR (json_extract(c.cj, '$[0]'), json_extract(c.cj, '$[1]'),
                            json_extract(c.cj, '$[2]')) > (c.bh, c.bd, c.bs))
              THEN json_extract(c.cj, '$[0]') ELSE c.bh END AS lh,
         CASE WHEN c.cj IS NOT NULL
                   AND (c.bh IS NULL
                        OR (json_extract(c.cj, '$[0]'), json_extract(c.cj, '$[1]'),
                            json_extract(c.cj, '$[2]')) > (c.bh, c.bd, c.bs))
              THEN json_extract(c.cj, '$[1]') ELSE c.bd END AS ld,
         CASE WHEN c.cj IS NOT NULL
                   AND (c.bh IS NULL
                        OR (json_extract(c.cj, '$[0]'), json_extract(c.cj, '$[1]'),
                            json_extract(c.cj, '$[2]')) > (c.bh, c.bd, c.bs))
              THEN json_extract(c.cj, '$[2]') ELSE c.bs END AS ls
    FROM c
)
SELECT l.kind_id, l.lot_id, l.location_id,
       l.start_qty
       + COALESCE((SELECT SUM(d.dq)
                     FROM (SELECT json_extract(payload, '$.qty') AS dq, hlc, dev, seq,
                                  json_extract(payload, '$.kind') AS kind_id,
                                  COALESCE(json_extract(payload, '$.lot'), '') AS lot_id,
                                  json_extract(payload, '$.loc') AS location_id
                             FROM event
                            WHERE type = 'stock.in'
                              AND json_extract(payload, '$.kind') = l.kind_id
                              AND COALESCE(json_extract(payload, '$.lot'), '') = l.lot_id
                              AND json_extract(payload, '$.loc') = l.location_id
                            UNION ALL
                            SELECT -json_extract(payload, '$.qty'), hlc, dev, seq,
                                  json_extract(payload, '$.kind'),
                                  COALESCE(json_extract(payload, '$.lot'), ''),
                                  json_extract(payload, '$.loc')
                              FROM event
                             WHERE type = 'stock.out'
                               AND json_extract(payload, '$.kind') = l.kind_id
                               AND COALESCE(json_extract(payload, '$.lot'), '') = l.lot_id
                               AND json_extract(payload, '$.loc') = l.location_id
                            UNION ALL
                            SELECT -json_extract(payload, '$.qty'), hlc, dev, seq,
                                  json_extract(payload, '$.kind'),
                                  COALESCE(json_extract(payload, '$.lot'), ''),
                                  json_extract(payload, '$.from')
                              FROM event
                             WHERE type = 'stock.move'
                               AND json_extract(payload, '$.kind') = l.kind_id
                               AND COALESCE(json_extract(payload, '$.lot'), '') = l.lot_id
                               AND json_extract(payload, '$.from') = l.location_id
                            UNION ALL
                            SELECT json_extract(payload, '$.qty'), hlc, dev, seq,
                                  json_extract(payload, '$.kind'),
                                  COALESCE(json_extract(payload, '$.lot'), ''),
                                  json_extract(payload, '$.to')
                              FROM event
                             WHERE type = 'stock.move'
                               AND json_extract(payload, '$.kind') = l.kind_id
                               AND COALESCE(json_extract(payload, '$.lot'), '') = l.lot_id
                               AND json_extract(payload, '$.to') = l.location_id
                            UNION ALL
                            SELECT -json_extract(i.value, '$.qty'), e.hlc, e.dev, e.seq,
                                  json_extract(i.value, '$.kind'),
                                  COALESCE(json_extract(i.value, '$.lot'), ''),
                                  json_extract(i.value, '$.loc')
                              FROM event e, json_each(e.payload, '$.inputs') AS i
                             WHERE e.type = 'stock.transform'
                               AND json_extract(i.value, '$.kind') = l.kind_id
                               AND COALESCE(json_extract(i.value, '$.lot'), '') = l.lot_id
                               AND json_extract(i.value, '$.loc') = l.location_id
                            UNION ALL
                            SELECT json_extract(o.value, '$.qty'), e.hlc, e.dev, e.seq,
                                  json_extract(o.value, '$.kind'),
                                  COALESCE(json_extract(o.value, '$.lot'), ''),
                                  json_extract(o.value, '$.loc')
                              FROM event e, json_each(e.payload, '$.outputs') AS o
                             WHERE e.type = 'stock.transform'
                               AND json_extract(o.value, '$.kind') = l.kind_id
                               AND COALESCE(json_extract(o.value, '$.lot'), '') = l.lot_id
                               AND json_extract(o.value, '$.loc') = l.location_id) AS d
                    WHERE l.lh IS NULL
                       OR (d.hlc, d.dev, d.seq) > (l.lh, l.ld, l.ls)), 0) AS qty,
       l.lh AS last_count_hlc
  FROM l;

-- hc: stock.in stock.out stock.count stock.move stock.transform
DELETE FROM fold_key;
INSERT INTO fold_key (kind_id, lot_id, location_id)
SELECT t.kind_id, t.lot_id, t.location_id
  FROM stock_touch_v AS t
 WHERE t.dev = ?1 AND t.seq = ?2;
INSERT INTO stock_level (kind_id, lot_id, location_id, qty, last_count_hlc)
SELECT v.kind_id, v.lot_id, v.location_id, v.qty, v.last_count_hlc
  FROM stock_level_v AS v
  WHERE true
 ON CONFLICT (kind_id, lot_id, location_id) DO UPDATE
  SET qty = excluded.qty, last_count_hlc = excluded.last_count_hlc;

-- ─────────────────────────── lots and units ───────────────────────────

-- hc: objects
-- the lots and the units an event names — a delivery's event included: the
-- units of its lines take their arrival from it
CREATE TEMP VIEW lot_touch_v AS
SELECT dev, seq, json_extract(payload, '$.lot') AS id
  FROM event WHERE type = 'lot.open'
UNION ALL
SELECT dev, seq, json_extract(payload, '$.id')
  FROM event WHERE type IN ('lot.upsert', 'lot.delete')
UNION ALL
SELECT e.dev, e.seq, json_extract(o.payload, '$.lot.id')
  FROM event e
  JOIN event o ON o.type = 'delivery_line.upsert'
   AND json_extract(o.payload, '$.id') = json_extract(e.payload, '$.id')
 WHERE e.type IN ('delivery_line.upsert', 'delivery_line.delete')
   AND json_type(o.payload, '$.lot.id') IS NOT NULL;

CREATE TEMP VIEW unit_touch_v AS
SELECT dev, seq, json_extract(payload, '$.unit') AS id
  FROM event WHERE type = 'unit.move'
UNION ALL
SELECT e.dev, e.seq, json_extract(o.payload, '$.unit.id')
  FROM event e
  JOIN event o ON o.type = 'delivery_line.upsert'
   AND json_extract(o.payload, '$.id') = json_extract(e.payload, '$.id')
 WHERE e.type IN ('delivery_line.upsert', 'delivery_line.delete')
   AND json_type(o.payload, '$.unit.id') IS NOT NULL
UNION ALL
SELECT d.dev, d.seq, json_extract(s.payload, '$.unit.id')
  FROM event d JOIN event s ON json_extract(s.payload, '$.delivery_id') = json_extract(d.payload, '$.id')
 WHERE d.type = 'delivery.record' AND s.type = 'delivery_line.upsert'
   AND json_type(s.payload, '$.unit') IS NOT NULL;

-- a lot (02 §4.1): made by the delivery line that names it, or by an
-- explicit lot.upsert (a transform's output lot); fields come from the
-- latest carrier of either, opened on the earliest lot.open. A lot whose
-- latest creating line is tombstoned (or moved to another lot) and which
-- has no later explicit upsert is soft-deleted, and revived by a later
-- creator (02 §1, D63).
CREATE TEMP VIEW lot_v AS
SELECT k.id AS id,
       COALESCE((SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.kind_id') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
          UNION ALL
          SELECT json_extract(s.payload, '$.kind_id'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1),
        (SELECT l.kind_id FROM lot l WHERE l.id = k.id)) AS kind_id,
       COALESCE((SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.qty') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
          UNION ALL
          SELECT json_extract(s.payload, '$.qty_initial'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1),
        (SELECT l.qty_initial FROM lot l WHERE l.id = k.id)) AS qty_initial,
       CASE WHEN EXISTS (
          SELECT 1 FROM event s
           WHERE ((s.type = 'delivery_line.upsert'
                   AND json_extract(s.payload, '$.lot.id') = k.id
                   AND json_type(s.payload, '$.lot.produced_on') IS NOT NULL)
               OR (s.type = 'lot.upsert'
                   AND json_extract(s.payload, '$.id') = k.id
                   AND json_type(s.payload, '$.produced_on') IS NOT NULL))
        ) THEN (SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.lot.produced_on') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
             AND json_type(s.payload, '$.lot.produced_on') IS NOT NULL
          UNION ALL
          SELECT json_extract(s.payload, '$.produced_on'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
             AND json_type(s.payload, '$.produced_on') IS NOT NULL
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.produced_on FROM lot l WHERE l.id = k.id) END AS produced_on,
       CASE WHEN EXISTS (
          SELECT 1 FROM event s
           WHERE ((s.type = 'delivery_line.upsert'
                   AND json_extract(s.payload, '$.lot.id') = k.id
                   AND json_type(s.payload, '$.lot.expires_on') IS NOT NULL)
               OR (s.type = 'lot.upsert'
                   AND json_extract(s.payload, '$.id') = k.id
                   AND json_type(s.payload, '$.expires_on') IS NOT NULL))
        ) THEN (SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.lot.expires_on') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
             AND json_type(s.payload, '$.lot.expires_on') IS NOT NULL
          UNION ALL
          SELECT json_extract(s.payload, '$.expires_on'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
             AND json_type(s.payload, '$.expires_on') IS NOT NULL
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.expires_on FROM lot l WHERE l.id = k.id) END AS expires_on,
       CASE WHEN EXISTS (
          SELECT 1 FROM event s
           WHERE ((s.type = 'delivery_line.upsert'
                   AND json_extract(s.payload, '$.lot.id') = k.id
                   AND json_type(s.payload, '$.lot.batch_code') IS NOT NULL)
               OR (s.type = 'lot.upsert'
                   AND json_extract(s.payload, '$.id') = k.id
                   AND json_type(s.payload, '$.batch_code') IS NOT NULL))
        ) THEN (SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.lot.batch_code') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
             AND json_type(s.payload, '$.lot.batch_code') IS NOT NULL
          UNION ALL
          SELECT json_extract(s.payload, '$.batch_code'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
             AND json_type(s.payload, '$.batch_code') IS NOT NULL
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.batch_code FROM lot l WHERE l.id = k.id) END AS batch_code,
       CASE WHEN EXISTS (
          SELECT 1 FROM event s
           WHERE ((s.type = 'delivery_line.upsert'
                   AND json_extract(s.payload, '$.lot.id') = k.id
                   AND json_type(s.payload, '$.lot.unit_cost_minor') IS NOT NULL)
               OR (s.type = 'lot.upsert'
                   AND json_extract(s.payload, '$.id') = k.id
                   AND json_type(s.payload, '$.unit_cost_minor') IS NOT NULL))
        ) THEN (SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.lot.unit_cost_minor') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
             AND json_type(s.payload, '$.lot.unit_cost_minor') IS NOT NULL
          UNION ALL
          SELECT json_extract(s.payload, '$.unit_cost_minor'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
             AND json_type(s.payload, '$.unit_cost_minor') IS NOT NULL
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.unit_cost_minor FROM lot l WHERE l.id = k.id) END AS unit_cost_minor,
       CASE WHEN EXISTS (
          SELECT 1 FROM event s
           WHERE ((s.type = 'delivery_line.upsert'
                   AND json_extract(s.payload, '$.lot.id') = k.id
                   AND json_type(s.payload, '$.lot.currency') IS NOT NULL)
               OR (s.type = 'lot.upsert'
                   AND json_extract(s.payload, '$.id') = k.id
                   AND json_type(s.payload, '$.currency') IS NOT NULL))
        ) THEN (SELECT x.v FROM (
          SELECT json_extract(s.payload, '$.lot.currency') AS v, s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'delivery_line.upsert'
             AND json_extract(s.payload, '$.lot.id') = k.id
             AND json_type(s.payload, '$.lot.currency') IS NOT NULL
          UNION ALL
          SELECT json_extract(s.payload, '$.currency'), s.hlc, s.dev, s.seq
            FROM event s
           WHERE s.type = 'lot.upsert'
             AND json_extract(s.payload, '$.id') = k.id
             AND json_type(s.payload, '$.currency') IS NOT NULL
        ) AS x ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.currency FROM lot l WHERE l.id = k.id) END AS currency,
       (SELECT MIN(x.od) FROM (
          SELECT (SELECT l.opened_on FROM lot l WHERE l.id = k.id) AS od
          UNION ALL
          SELECT json_extract(o.payload, '$.on')
            FROM event o
           WHERE o.type = 'lot.open' AND json_extract(o.payload, '$.lot') = k.id
        ) AS x) AS opened_on,
       CASE WHEN EXISTS (
          SELECT 1 FROM event e
           WHERE (e.type IN ('lot.upsert', 'lot.delete')
                  AND json_extract(e.payload, '$.id') = k.id)
              OR (e.type = 'delivery_line.upsert'
                  AND json_extract(e.payload, '$.lot.id') = k.id)
              OR (e.type = 'delivery_line.delete'
                  AND (SELECT dl.lot_id FROM delivery_line dl
                        WHERE dl.id = json_extract(e.payload, '$.id')) = k.id)
        ) THEN (SELECT CASE WHEN x.active = 1 THEN NULL ELSE x.hlc END
          FROM (
            SELECT e.hlc, e.dev, e.seq,
                   CASE WHEN e.type = 'lot.upsert' THEN 1 ELSE 0 END AS active
              FROM event e
             WHERE e.type IN ('lot.upsert', 'lot.delete')
               AND json_extract(e.payload, '$.id') = k.id
            UNION ALL
            SELECT m.hlc, m.dev, m.seq,
                   CASE WHEN m.type = 'delivery_line.upsert'
                             AND json_extract(m.payload, '$.lot.id') = k.id
                        THEN 1 ELSE 0 END AS active
              FROM event u
              JOIN event m ON m.type IN ('delivery_line.upsert', 'delivery_line.delete')
               AND json_extract(m.payload, '$.id') = json_extract(u.payload, '$.id')
             WHERE u.type = 'delivery_line.upsert'
               AND json_extract(u.payload, '$.lot.id') = k.id
               AND (m.hlc, m.dev, m.seq) = (
                 SELECT m2.hlc, m2.dev, m2.seq FROM event m2
                  WHERE m2.type IN ('delivery_line.upsert', 'delivery_line.delete')
                    AND json_extract(m2.payload, '$.id') = json_extract(u.payload, '$.id')
                  ORDER BY m2.hlc DESC, m2.dev DESC, m2.seq DESC LIMIT 1)
            UNION ALL
            SELECT m.hlc, m.dev, m.seq, 0
              FROM event m
             WHERE m.type = 'delivery_line.delete'
               AND (SELECT dl.lot_id FROM delivery_line dl
                     WHERE dl.id = json_extract(m.payload, '$.id')) = k.id
          ) AS x
         ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT l.deleted_at FROM lot l WHERE l.id = k.id) END AS deleted_at
  FROM fold_id AS k;

-- a unit (02 §4.2): made by the delivery line that names it, with what the
-- line says of it; in the inbox of its delivery from the delivery's day
-- until it is moved; then where, and held by whom, the latest unit.move
-- says; its status as the latest move that names one says, else ok (a
-- delivered item has been placed). is_equipment no event sets yet. A unit
-- whose latest creating line is tombstoned (or moved to another unit) is
-- soft-deleted, and revived by a later creator (02 §1, D63).
CREATE TEMP VIEW unit_v AS
SELECT k.id AS id,
       COALESCE((SELECT json_extract(s.payload, '$.kind_id')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT u.kind_id FROM unit u WHERE u.id = k.id)) AS kind_id,
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.serial') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.unit.serial')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.serial') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT u.serial FROM unit u WHERE u.id = k.id) END AS serial,
       CASE WHEN EXISTS (SELECT 1 FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id
           AND json_type(m.payload, '$.status') IS NOT NULL)
       THEN (SELECT json_extract(m.payload, '$.status')
          FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id
           AND json_type(m.payload, '$.status') IS NOT NULL
         ORDER BY m.hlc DESC, m.dev DESC, m.seq DESC LIMIT 1)
       ELSE COALESCE((SELECT u.status FROM unit u WHERE u.id = k.id), 'ok') END AS status,
       0 AS is_equipment,
       COALESCE((SELECT json_extract(d.payload, '$.on')
          FROM event d
         WHERE d.type = 'delivery.record' AND json_extract(d.payload, '$.id') =
               (SELECT json_extract(s.payload, '$.delivery_id')
                  FROM event s
                 WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
                 ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
         ORDER BY d.hlc DESC, d.dev DESC, d.seq DESC LIMIT 1),
        (SELECT u.acquired_on FROM unit u WHERE u.id = k.id)) AS acquired_on,
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.price_minor') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.unit.price_minor')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.price_minor') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT u.price_minor FROM unit u WHERE u.id = k.id) END AS price_minor,
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.currency') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.unit.currency')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.currency') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT u.currency FROM unit u WHERE u.id = k.id) END AS currency,
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.warranty_until') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.unit.warranty_until')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.warranty_until') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT u.warranty_until FROM unit u WHERE u.id = k.id) END AS warranty_until,
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.home_location_id') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.unit.home_location_id')
          FROM event s
         WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
           AND json_type(s.payload, '$.unit.home_location_id') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT u.home_location_id FROM unit u WHERE u.id = k.id) END AS home_location_id,
       CASE WHEN EXISTS (SELECT 1 FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id)
       THEN (SELECT json_extract(m.payload, '$.to')
          FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id
         ORDER BY m.hlc DESC, m.dev DESC, m.seq DESC LIMIT 1)
       ELSE COALESCE((SELECT u.current_location_id FROM unit u WHERE u.id = k.id),
                (SELECT json_extract(d.payload, '$.inbox')
                   FROM event d
                  WHERE d.type = 'delivery.record' AND json_extract(d.payload, '$.id') =
                        (SELECT json_extract(s.payload, '$.delivery_id')
                           FROM event s
                          WHERE s.type = 'delivery_line.upsert' AND json_extract(s.payload, '$.unit.id') = k.id
                          ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
                  ORDER BY d.hlc DESC, d.dev DESC, d.seq DESC LIMIT 1)) END AS current_location_id,
       CASE WHEN EXISTS (SELECT 1 FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id)
       THEN (SELECT json_extract(m.payload, '$.holder')
          FROM event m
         WHERE m.type = 'unit.move' AND json_extract(m.payload, '$.unit') = k.id
         ORDER BY m.hlc DESC, m.dev DESC, m.seq DESC LIMIT 1)
       ELSE (SELECT u.holder_person_id FROM unit u WHERE u.id = k.id) END AS holder_person_id,
       CASE WHEN EXISTS (
          SELECT 1 FROM event e
           WHERE (e.type = 'delivery_line.upsert'
                  AND json_extract(e.payload, '$.unit.id') = k.id)
              OR (e.type = 'delivery_line.delete'
                  AND (SELECT dl.unit_id FROM delivery_line dl
                        WHERE dl.id = json_extract(e.payload, '$.id')) = k.id)
        ) THEN (SELECT CASE WHEN x.active = 1 THEN NULL ELSE x.hlc END
          FROM (
            SELECT m.hlc, m.dev, m.seq,
                   CASE WHEN m.type = 'delivery_line.upsert'
                             AND json_extract(m.payload, '$.unit.id') = k.id
                        THEN 1 ELSE 0 END AS active
              FROM event u
              JOIN event m ON m.type IN ('delivery_line.upsert', 'delivery_line.delete')
               AND json_extract(m.payload, '$.id') = json_extract(u.payload, '$.id')
             WHERE u.type = 'delivery_line.upsert'
               AND json_extract(u.payload, '$.unit.id') = k.id
               AND (m.hlc, m.dev, m.seq) = (
                 SELECT m2.hlc, m2.dev, m2.seq FROM event m2
                  WHERE m2.type IN ('delivery_line.upsert', 'delivery_line.delete')
                    AND json_extract(m2.payload, '$.id') = json_extract(u.payload, '$.id')
                  ORDER BY m2.hlc DESC, m2.dev DESC, m2.seq DESC LIMIT 1)
            UNION ALL
            SELECT m.hlc, m.dev, m.seq, 0
              FROM event m
             WHERE m.type = 'delivery_line.delete'
               AND (SELECT dl.unit_id FROM delivery_line dl
                     WHERE dl.id = json_extract(m.payload, '$.id')) = k.id
          ) AS x
         ORDER BY x.hlc DESC, x.dev DESC, x.seq DESC LIMIT 1)
        ELSE (SELECT u.deleted_at FROM unit u WHERE u.id = k.id) END AS deleted_at
  FROM fold_id AS k;

-- hc: lot.open lot.upsert lot.delete delivery_line.upsert delivery_line.delete unit.move delivery.record
DELETE FROM fold_id;
INSERT INTO fold_id (id)
SELECT DISTINCT t.id FROM lot_touch_v AS t WHERE t.dev = ?1 AND t.seq = ?2;
INSERT INTO lot (id, kind_id, qty_initial, produced_on, expires_on, opened_on, batch_code, unit_cost_minor, currency, deleted_at)
SELECT v.id, v.kind_id, v.qty_initial, v.produced_on, v.expires_on, v.opened_on, v.batch_code, v.unit_cost_minor, v.currency, v.deleted_at
  FROM lot_v AS v
  WHERE true
 ON CONFLICT (id) DO UPDATE SET
  kind_id = excluded.kind_id, qty_initial = excluded.qty_initial, produced_on = excluded.produced_on,
  expires_on = excluded.expires_on, opened_on = excluded.opened_on, batch_code = excluded.batch_code,
  unit_cost_minor = excluded.unit_cost_minor, currency = excluded.currency, deleted_at = excluded.deleted_at;
DELETE FROM fold_id;
INSERT INTO fold_id (id)
SELECT DISTINCT t.id FROM unit_touch_v AS t WHERE t.dev = ?1 AND t.seq = ?2;
INSERT INTO unit (id, kind_id, serial, status, is_equipment, acquired_on, price_minor, currency, warranty_until, home_location_id, current_location_id, holder_person_id, deleted_at)
SELECT v.id, v.kind_id, v.serial, v.status, v.is_equipment, v.acquired_on, v.price_minor, v.currency, v.warranty_until, v.home_location_id, v.current_location_id, v.holder_person_id, v.deleted_at
  FROM unit_v AS v
  WHERE true
 ON CONFLICT (id) DO UPDATE SET
  kind_id = excluded.kind_id, serial = excluded.serial, status = excluded.status,
  is_equipment = excluded.is_equipment, acquired_on = excluded.acquired_on,
  price_minor = excluded.price_minor, currency = excluded.currency,
  warranty_until = excluded.warranty_until, home_location_id = excluded.home_location_id,
  current_location_id = excluded.current_location_id, holder_person_id = excluded.holder_person_id,
  deleted_at = excluded.deleted_at;

-- ─────────────────────────── orders ───────────────────────────

-- An order (02 §7.2, 07 §2): every field from the latest event that carries
-- it; its status also from an order.cancel, which is one for 'cancelled'.
-- The statuses a delivery implies — partially delivered, delivered — are
-- not derived here: the status is what the events say. A snapshot baseline
-- keeps the fields no event after the boundary carries.
-- hc: order.create order.update order.cancel
INSERT INTO purchase_order (id, "on", supplier_id, status, currency, origin)
SELECT r.k0,
       COALESCE((SELECT json_extract(s.payload, '$.on')
          FROM event s
         WHERE s.type IN ('order.create', 'order.update') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.on') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT o."on" FROM purchase_order o WHERE o.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.supplier')
          FROM event s
         WHERE s.type IN ('order.create', 'order.update') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.supplier') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT o.supplier_id FROM purchase_order o WHERE o.id = r.k0)),
       COALESCE((SELECT CASE s.type WHEN 'order.cancel' THEN 'cancelled' ELSE json_extract(s.payload, '$.status') END
          FROM event s
         WHERE s.type IN ('order.create', 'order.update', 'order.cancel')
           AND json_extract(s.payload, '$.id') = r.k0
           AND (s.type = 'order.cancel' OR json_type(s.payload, '$.status') IS NOT NULL)
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT o.status FROM purchase_order o WHERE o.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.currency')
          FROM event s
         WHERE s.type IN ('order.create', 'order.update') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.currency') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT o.currency FROM purchase_order o WHERE o.id = r.k0)),
       CASE WHEN EXISTS (SELECT 1 FROM event s
         WHERE s.type IN ('order.create', 'order.update') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.origin') IS NOT NULL)
       THEN (SELECT json_extract(s.payload, '$.origin')
          FROM event s
         WHERE s.type IN ('order.create', 'order.update') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.origin') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1)
       ELSE (SELECT o.origin FROM purchase_order o WHERE o.id = r.k0) END
  FROM (SELECT json_extract(payload, '$.id') AS k0 FROM event WHERE dev = ?1 AND seq = ?2) AS r
  WHERE true
 ON CONFLICT (id) DO UPDATE SET
  "on" = excluded."on", supplier_id = excluded.supplier_id, status = excluded.status,
  currency = excluded.currency, origin = excluded.origin;

-- ─────────────────────────── proposals ───────────────────────────

-- A proposal (08 §3.2): pending from its creation, approved or rejected by
-- the latest decision; its author the device of the event that created it.
-- decided_by stays empty: the decision event names no user.
-- hc: proposal.create proposal.decide
INSERT INTO proposal (id, author_device_id, kind, title, status, items, decided_by, decided_at, note)
SELECT r.k0,
       COALESCE((SELECT s.dev FROM event s
         WHERE s.type = 'proposal.create' AND json_extract(s.payload, '$.id') = r.k0
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.author_device_id FROM proposal p WHERE p.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.kind')
          FROM event s
         WHERE s.type IN ('proposal.create', 'proposal.decide') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.kind') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.kind FROM proposal p WHERE p.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.title')
          FROM event s
         WHERE s.type IN ('proposal.create', 'proposal.decide') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.title') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.title FROM proposal p WHERE p.id = r.k0)),
       COALESCE((SELECT CASE s.type
                 WHEN 'proposal.create' THEN 'pending'
                 ELSE CASE json_extract(s.payload, '$.decision') WHEN 'approve' THEN 'approved' ELSE 'rejected' END
               END
          FROM event s
         WHERE s.type IN ('proposal.create', 'proposal.decide') AND json_extract(s.payload, '$.id') = r.k0
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.status FROM proposal p WHERE p.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.items')
          FROM event s
         WHERE s.type IN ('proposal.create', 'proposal.decide') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.items') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.items FROM proposal p WHERE p.id = r.k0)),
       NULL,
       COALESCE((SELECT CASE s.type WHEN 'proposal.decide' THEN s.hlc END
          FROM event s
         WHERE s.type = 'proposal.decide' AND json_extract(s.payload, '$.id') = r.k0
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.decided_at FROM proposal p WHERE p.id = r.k0)),
       COALESCE((SELECT json_extract(s.payload, '$.note')
          FROM event s
         WHERE s.type IN ('proposal.create', 'proposal.decide') AND json_extract(s.payload, '$.id') = r.k0
           AND json_type(s.payload, '$.note') IS NOT NULL
         ORDER BY s.hlc DESC, s.dev DESC, s.seq DESC LIMIT 1),
        (SELECT p.note FROM proposal p WHERE p.id = r.k0))
  FROM (SELECT json_extract(payload, '$.id') AS k0 FROM event WHERE dev = ?1 AND seq = ?2) AS r
  WHERE true
 ON CONFLICT (id) DO UPDATE SET
  author_device_id = excluded.author_device_id, kind = excluded.kind, title = excluded.title,
  status = excluded.status, items = excluded.items, decided_by = excluded.decided_by,
  decided_at = excluded.decided_at, note = excluded.note;

-- ─────────────────────────── conflicts ───────────────────────────

-- A user's decision (D54) is recorded as a conflict.resolve event; an open
-- conflict this phone detected stays open until one arrives. A 'wait'
-- leaves it waiting for a peer or a bundle; every other choice closes it.
-- hc: conflict.resolve
INSERT INTO conflict (id, kind, detail, state, choice, note, created_hlc, resolved_hlc)
SELECT json_extract(payload, '$.conflict'), 'resolved', '{}',
       CASE WHEN json_extract(payload, '$.choice') = 'wait'
            THEN 'waiting' ELSE 'resolved' END,
       json_extract(payload, '$.choice'),
       json_extract(payload, '$.note'),
       hlc,
       CASE WHEN json_extract(payload, '$.choice') = 'wait' THEN NULL ELSE hlc END
  FROM event WHERE dev = ?1 AND seq = ?2
 ON CONFLICT (id) DO UPDATE SET
  state = excluded.state, choice = excluded.choice, note = excluded.note,
  resolved_hlc = excluded.resolved_hlc;

-- ─────────────────────────── kind merges ───────────────────────────

-- A merge records the redirects of its merged ids to the survivor and
-- repoints the redirects that led to a merged id (02 §3.1, 10 §5); the
-- history and state rows keep their old kind ids, the views resolve them.
-- hc: kind.merge
INSERT INTO kind_redirect (old_id, kind_id)
SELECT j.value, json_extract(s.payload, '$.survivor')
  FROM event s, json_each(s.payload, '$.merged') AS j
 WHERE s.dev = ?1 AND s.seq = ?2
   AND j.value <> json_extract(s.payload, '$.survivor')
 ON CONFLICT (old_id) DO UPDATE SET kind_id = excluded.kind_id;
UPDATE kind_redirect
   SET kind_id = (SELECT json_extract(s.payload, '$.survivor')
                    FROM event s WHERE s.dev = ?1 AND s.seq = ?2)
 WHERE kind_id IN (SELECT j.value FROM event s, json_each(s.payload, '$.merged') AS j
                    WHERE s.dev = ?1 AND s.seq = ?2);

