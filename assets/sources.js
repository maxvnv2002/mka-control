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
  const receive = event => {
    try { handlers.packet(JSON.parse(event.data)); }
    catch { handlers.invalid(); }
  };
  source.onopen = () => handlers.status('connected');
  source.onmessage = receive;
  source.addEventListener('telemetry', receive);
  source.onerror = () => handlers.status(source.readyState === EventSource.CLOSED ? 'closed' : 'reconnecting');
  // Native EventSource reconnects and sends Last-Event-ID, if the server emits id:.
  return {stop: () => source.close()};
}
