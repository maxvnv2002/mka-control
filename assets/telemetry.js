const finite = value => typeof value === 'number' && Number.isFinite(value) && Math.abs(value) <= 1e12 ? value : null;
const bounded = (value, min, max) => {
  const number = finite(value);
  return number !== null && number >= min && number <= max ? number : null;
};
const vector = value => Object.fromEntries(['x','y','z'].map(axis => [axis, finite(value?.[axis])]));

export const channels = [1, 2, 3];
export const uint32 = value => Number.isInteger(value) && value >= 0 && value <= 0xffffffff;
const channelState = value => value === 0 || value === 1 ? value : null;

function sourceOf(value) {
  if (value?.protocol_version !== 2 || !Number.isInteger(value.spacecraft_id) ||
      value.spacecraft_id < 0 || value.spacecraft_id > 255 ||
      !uint32(value.session_id) || !uint32(value.packet_id) || !uint32(value.uptime_ms)) return null;
  const {spacecraft_id, session_id, packet_id, uptime_ms, protocol_version} = value;
  return {spacecraft_id, session_id, packet_id, uptime_ms, protocol_version};
}

export function sameCraftSession(a, b) {
  if (!a?.source && !b?.source) return a?.session_id === b?.session_id;
  return !!a?.source && !!b?.source && a.source.spacecraft_id === b.source.spacecraft_id &&
    a.source.session_id === b.source.session_id;
}

// Unknown measurement fields are ignored, optional fields remain null, never zero.
export function normalizePacket(raw) {
  if (!raw || raw.version !== 1 || typeof raw.session_id !== 'string' || !raw.session_id.length ||
      raw.session_id.length > 128 || !Number.isSafeInteger(raw.packet_id) || raw.packet_id < 0 ||
      !Number.isSafeInteger(raw.timestamp_ms) || raw.timestamp_ms < 0 || raw.timestamp_ms > 8640000000000000 ||
      !raw.data || typeof raw.data !== 'object' || Array.isArray(raw.data)) {
    throw new Error('Некорректный пакет или неподдерживаемая версия');
  }
  const d = raw.data, gps = d.gps, heading = finite(d.compass_heading_deg);
  const lat = bounded(gps?.latitude_deg, -90, 90), lng = bounded(gps?.longitude_deg, -180, 180);
  const fix = ['2d', '3d'].includes(gps?.fix) ? gps.fix : 'none';
  return {
    version: 1, session_id: raw.session_id, packet_id: raw.packet_id, timestamp_ms: raw.timestamp_ms,
    source: sourceOf(raw.source),
    onboard_ms: uint32(raw.onboard_ms) ? raw.onboard_ms : null,
    data: {
      compass_heading_deg: heading !== null && heading >= 0 && heading < 360 ? heading : null,
      magnetometer_uT: vector(d.magnetometer_uT),
      batteries: Object.fromEntries(channels.map(channel => {
        const battery = d.batteries?.[channel];
        return [channel, {voltage_v: bounded(battery?.voltage_v, 0, Infinity),
          percent: bounded(battery?.percent, 0, 100)}];
      })),
      transistors: Object.fromEntries(channels.map(channel => [channel, channelState(d.transistors?.[channel])])),
      battery_v: bounded(d.battery_v, 0, Infinity),
      battery_percent: bounded(d.battery_percent, 0, 100),
      solar_v: bounded(d.solar_v, 0, Infinity),
      temperature_c: finite(d.temperature_c),
      gyro_deg_s: vector(d.gyro_deg_s), accel_m_s2: vector(d.accel_m_s2),
      gps: {
        fix, latitude_deg: lat, longitude_deg: lng,
        valid: fix !== 'none' && lat !== null && lng !== null,
        altitude_m: raw.source?.protocol_version === 2 && fix !== '3d' ? null : finite(gps?.altitude_m), speed_m_s: bounded(gps?.speed_m_s, 0, Infinity),
        course_deg: bounded(gps?.course_deg, 0, 359.999999),
        vertical_speed_m_s: finite(gps?.vertical_speed_m_s),
        satellites: Number.isInteger(gps?.satellites) ? bounded(gps.satellites, 0, 255) : null,
        accuracy_m: bounded(gps?.accuracy_m, 0, Infinity),
      },
      radio: {rssi_dbm: finite(d.radio?.rssi_dbm), snr_db: finite(d.radio?.snr_db)},
    },
  };
}

export function createTelemetryStore(limit) {
  let history = [], session = null, gaps = 0, revision = 0;
  const retiredSessions = new Set();
  return {
    get history() { return history; },
    get latest() { return history.at(-1); },
    get gaps() { return gaps; },
    get revision() { return revision; },
    add(raw) {
      const packet = normalizePacket(raw);
      if (packet.session_id !== session) {
        if (retiredSessions.has(packet.session_id)) return false;
        if (session !== null) retiredSessions.add(session);
        if (retiredSessions.size > 16) retiredSessions.delete(retiredSessions.values().next().value);
        session = packet.session_id; history = []; gaps = 0;
      }
      const previous = history.at(-1);
      // IDs and timestamps are monotonic within one station session.
      // Replayed duplicates and late packets never move the UI backwards.
      if (previous && (packet.packet_id <= previous.packet_id || packet.timestamp_ms < previous.timestamp_ms)) return false;
      if (previous) gaps += Math.max(0, packet.packet_id - previous.packet_id - 1);
      history.push(packet);
      if (history.length > limit) history.splice(0, history.length - limit);
      revision++;
      return true;
    },
  };
}

export function trackSegments(history, gapAfterMs) {
  const segments = []; let segment = [], previous = null;
  for (const packet of history) {
    if (!packet.data.gps.valid) { segment = []; previous = null; continue; }
    if (!previous || !sameCraftSession(packet, previous) || packet.packet_id !== previous.packet_id + 1 || packet.timestamp_ms - previous.timestamp_ms > gapAfterMs) {
      segment = []; segments.push(segment);
    }
    segment.push([packet.data.gps.latitude_deg, packet.data.gps.longitude_deg]);
    previous = packet;
  }
  return segments;
}

export const csvColumns = [
  ['timestamp_utc', p => new Date(p.timestamp_ms).toISOString()],
  ['session_id', p => p.session_id], ['packet_id', p => p.packet_id],
  ...['battery_v','solar_v','battery_percent','temperature_c'].map(key => [key, p => p.data[key]]),
  ...['gyro_deg_s','accel_m_s2'].flatMap(key => ['x','y','z'].map(axis => [`${key}_${axis}`, p => p.data[key][axis]])),
  ...['latitude_deg','longitude_deg','altitude_m','speed_m_s','course_deg','vertical_speed_m_s','fix','satellites','accuracy_m']
    .map(key => [`gps_${key}`, p => p.data.gps[key]]),
  ['rssi_dbm', p => p.data.radio.rssi_dbm], ['snr_db', p => p.data.radio.snr_db],
  ['spacecraft_id', p => p.source?.spacecraft_id], ['source_session_id', p => p.source?.session_id],
  ['source_packet_id', p => p.source?.packet_id], ['onboard_ms', p => p.source?.uptime_ms ?? p.onboard_ms],
  ['radio_protocol_version', p => p.source?.protocol_version],
  ['compass_heading_deg', p => p.data.compass_heading_deg],
  ...['x','y','z'].map(axis => [`magnetometer_uT_${axis}`, p => p.data.magnetometer_uT[axis]]),
  ...channels.flatMap(channel => [
    [`battery_${channel}_voltage_v`, p => p.data.batteries[channel].voltage_v],
    [`battery_${channel}_percent`, p => p.data.batteries[channel].percent],
    [`transistor_${channel}`, p => p.data.transistors[channel]],
  ]),
];
const csvCell = value => {
  // Guard spreadsheet formula injection in externally supplied session IDs.
  let text = value == null ? '' : String(value);
  if (typeof value === 'string' && /^[=+\-@\t\r]/.test(text)) text = "'" + text;
  return `"${text.replaceAll('"', '""')}"`;
};
export function telemetryCSV(history) {
  return [csvColumns.map(([name]) => name).join(','),
    ...history.map(packet => csvColumns.map(([, read]) => csvCell(read(packet))).join(','))].join('\r\n');
}
