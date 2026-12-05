export async function startMockSource(config, handlers) {
  const response = await fetch(config.mockUrl);
  if (!response.ok) throw new Error(`Не удалось загрузить демоданные (${response.status})`);
  const fixture = await response.json();
  if (!Array.isArray(fixture.packets) || !fixture.packets.length) throw new Error('Файл демоданных пуст');
  const initial = Math.min(fixture.initial_packets || 1, fixture.packets.length);
  const offset = Date.now() - fixture.packets[initial - 1].timestamp_ms;
  const emit = packet => handlers.packet({...packet, timestamp_ms: packet.timestamp_ms + offset});
  // Replay times are shifted together; distances and measurements stay in the JSON.
  fixture.packets.slice(0, initial).forEach(emit);
  handlers.status('connected');
  let index = initial, transmitting = true, closed = false;
  const buffered = [];
  handlers.transmission?.('transmitting');
  const timer = setInterval(() => {
    if (index >= fixture.packets.length) {
      clearInterval(timer);
      if (transmitting) handlers.status('ended');
      return;
    }
    const packet = fixture.packets[index++];
    if (transmitting) emit(packet); else buffered.push(packet);
  }, fixture.interval_ms || 2000);
  return {
    stop() { closed = true; clearInterval(timer); },
    async setTransmissionEnabled(enabled) {
      if (closed || typeof enabled !== 'boolean') throw new Error('Управление передачей недоступно');
      transmitting = enabled;
      if (enabled) buffered.splice(0).forEach(emit);
      const status = enabled ? 'transmitting' : 'stopped';
      handlers.transmission?.(status);
      if (enabled && index >= fixture.packets.length) handlers.status('ended');
      return status;
    },
  };
}

export function startSSESource(config, handlers) {
  const source = new EventSource(config.sseUrl);
  let closed = false, clockReady = false, clockTimer, clockRequest;
  function sendBrowserTime() {
    if (!config.stationTimeUrl || clockReady || closed || clockRequest) return;
    const controller = new AbortController();
    clockRequest = controller;
    const timeout = setTimeout(() => controller.abort(), 5000);
    fetch(`${config.stationTimeUrl}?unix_ms=${Date.now()}`, {
      method: 'POST', headers: {'X-MKA-Clock': '1'}, signal: controller.signal,
    }).catch(() => {}).finally(() => {
      clearTimeout(timeout);
      clockRequest = undefined;
      // Wait for the station's SSE status even if the POST succeeded.
      if (!closed && !clockReady) clockTimer = setTimeout(sendBrowserTime, 10000);
    });
  }
  const receive = event => {
    try { handlers.packet(JSON.parse(event.data)); }
    catch { handlers.invalid(); }
  };
  const open = () => { if (!closed) handlers.status('connected'); };
  const failed = () => {
    if (!closed) handlers.status(source.readyState === EventSource.CLOSED ? 'closed' : 'reconnecting');
  };
  const events = {
    telemetry: receive,
    station_clock(event) {
      let status;
      try { status = JSON.parse(event.data); } catch { return; }
      if (typeof status?.synchronized !== 'boolean') return;
      clockReady = status.synchronized;
      clearTimeout(clockTimer);
      handlers.clock?.(clockReady);
      if (!clockReady) sendBrowserTime();
    },
    history_gap: () => handlers.historyGap?.(),
    power_status: () => handlers.power?.(),
    command_status(event) {
      let status;
      try { status = JSON.parse(event.data); } catch { return; }
      handlers.command?.(status);
    },
  };
  source.onopen = open;
  source.onmessage = receive;
  source.onerror = failed;
  for (const [name, listener] of Object.entries(events)) source.addEventListener(name, listener);
  // Native EventSource reconnects and sends Last-Event-ID, if the server emits id:.
  return {stop() {
    closed = true;
    clearTimeout(clockTimer);
    clockRequest?.abort();
    source.onopen = source.onmessage = source.onerror = null;
    for (const [name, listener] of Object.entries(events)) source.removeEventListener?.(name, listener);
    source.close();
  }};
}

// An aborted or malformed POST is ambiguous: callers never repeat it automatically.
export async function requestJSON(url, options = {}, parentSignal, expected) {
  const controller = new AbortController();
  const cancel = () => controller.abort();
  if (parentSignal?.aborted) cancel();
  parentSignal?.addEventListener('abort', cancel, {once: true});
  const timeout = setTimeout(cancel, 4000);
  try {
    const response = await fetch(url, {...options, cache: 'no-store', signal: controller.signal});
    if (!response.ok) {
      const body = await response.json().catch(() => null);
      throw Object.assign(new Error(`HTTP ${response.status}`), {
        status: response.status, reason: typeof body?.error === 'string' ? body.error : '',
      });
    }
    if (expected !== undefined && response.status !== expected) throw new Error('Unexpected HTTP status');
    return await response.json();
  } finally {
    clearTimeout(timeout);
    parentSignal?.removeEventListener('abort', cancel);
  }
}

export function watchStation(config, handlers) {
  const controller = new AbortController();
  let busy = false, snapshotBusy = false, snapshotRequested = true, timer, lastBoot;
  async function refresh() {
    if (busy || controller.signal.aborted) return;
    busy = true;
    clearTimeout(timer);
    try {
      const status = await requestJSON(config.stationStatusUrl, {}, controller.signal);
      if (controller.signal.aborted) return;
      if (!Number.isSafeInteger(status?.boot_id) || !status.radio || typeof status.radio !== 'object') {
        throw new Error('Invalid station status');
      }
      if (lastBoot !== status.boot_id) snapshotRequested = true;
      lastBoot = status.boot_id;
      handlers.station(status);
      if (handlers.needsSnapshot?.()) snapshotRequested = true;
      if (snapshotRequested && !snapshotBusy) {
        snapshotBusy = true;
        snapshotRequested = false;
        requestJSON(config.latestUrl, {}, controller.signal).then(packet => {
          if (!controller.signal.aborted) handlers.snapshot(packet);
        }).catch(() => {}).finally(() => {snapshotBusy = false;});
      }
    } catch {
      snapshotRequested = true;
      if (!controller.signal.aborted) handlers.station(null);
    } finally {
      busy = false;
      if (!controller.signal.aborted) timer = setTimeout(refresh, config.stationPollMs);
    }
  }
  void refresh();
  return {
    reconnect() { snapshotRequested = true; void refresh(); },
    refresh() { void refresh(); },
    stop() { controller.abort(); clearTimeout(timer); },
  };
}
