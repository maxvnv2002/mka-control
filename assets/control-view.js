import {channels} from './telemetry.js?v=control-4';
import {reconcile} from './commands.js?v=control-4';

const states = {0:'OFF', 1:'ON'};
const radioErrors = {
  uart:'Ошибка UART', aux_timeout:'Тайм-аут AUX', register_reply_timeout:'Нет ответа регистров',
  invalid_register_reply:'Некорректный ответ E220', incompatible_radio_profile:'Несовместимый профиль E220',
  register_verify_failed:'Настройки E220 не подтверждены', tx_aux_timeout:'Тайм-аут завершения передачи',
  manual_disarm:'TX остановлен оператором', session_unavailable:'Сеанс команд недоступен',
  profile_not_qualified:'Профиль не допущен к передаче',
};
const startupStates = {
  pending:'Ожидание проверки E220', armed:'TX разрешён при запуске',
  manual_override:'TX разрешён вручную', initialization_failed:'Ошибка инициализации',
  blocked:'TX запрещён', suppressed:'Автозапуск отменён',
};
const reasons = {
  radio_unavailable:'Радиопередача недоступна', command_queue_full:'Очередь станции заполнена',
  command_origin:'Станция отклонила источник запроса', invalid_command:'Станция отклонила параметры',
  tx_failed:'Ошибка передачи', spacecraft_session_changed:'Сменился сеанс МКА',
  unknown_ack:'МКА сообщил неизвестный результат', ack_timeout:'Подтверждение не получено',
  queue_timeout:'Истёк срок отправки', client_timeout:'Подтверждение не получено',
  station_changed:'Сменился сеанс станции', unknown_command:'Станция больше не хранит команду',
  request_lost:'Ответ станции потерян', invalid_response:'Ответ станции не удалось подтвердить',
};

const time = value => new Date(value).toLocaleTimeString('ru-RU');
const age = ms => ms == null ? '—' : `${Math.max(0, Math.floor(ms / 1000))} с назад`;
const finite = value => typeof value === 'number' && Number.isFinite(value) ? value : null;
const metric = (value, suffix = '', digits = 0) => {
  const number = finite(value);
  return number === null ? '—' : number.toLocaleString('ru-RU', {maximumFractionDigits:digits}) + suffix;
};
const set = (element, value) => {if (element.textContent !== value) element.textContent = value;};

function statusText(command) {
  switch (command?.status) {
    case 'submitting': return 'Отправка команды…';
    case 'queued': return command.reason === 'ack_timeout' ? 'Ожидание повторной отправки' : 'Команда в очереди';
    case 'sent': return 'Команда отправлена';
    case 'awaiting_ack': return 'Ожидание подтверждения…';
    case 'executed': return 'Команда выполнена';
    case 'rejected': return 'Команда отклонена';
    case 'timeout': return reasons[command.reason] || 'Подтверждение не получено';
    case 'error': return reasons[command.reason] || 'Станция отклонила команду';
    case 'mismatch': return 'Состояние в ACK не совпало с запросом';
    case 'unknown': return `${reasons[command.reason] || 'Нет ответа'}. Результат неизвестен`;
    default: return '';
  }
}

function eventTime(uptime, command, station) {
  if (uptime == null) return '—';
  const epoch = station?.clock?.epoch_ms;
  return station?.radio?.command_session_id === command.session && Number.isSafeInteger(epoch)
    ? time(epoch + uptime) : `+${(uptime / 1000).toLocaleString('ru-RU', {maximumFractionDigits:1})} с от запуска`;
}

const bytes = value => value == null ? '—' :
  value >= 1024 ** 3 ? metric(value / 1024 ** 3, ' ГиБ', 2) : metric(value / 1024 ** 2, ' МиБ', 1);

const sdStates = {
  disabled:'Выключена', starting:'Инициализация', ready:'Запись доступна', no_card:'Карта не обнаружена',
  mount_error:'Карта недоступна или не монтируется', full:'Предел архива или карты',
  write_error:'Ошибка записи', worker_error:'Не запустилась задача записи',
};
const archiveStates = {
  mounted:'Смонтирован', not_checked:'Не проверен', uninitialized:'Раздел пуст',
  partition_missing:'Нет раздела', read_failed:'Ошибка чтения раздела', mount_failed:'Ошибка монтирования',
};

function mountStorageView() {
  const panel = document.querySelector('[data-storage]');
  const summary = panel.querySelector('[data-storage-mode]');
  const list = panel.querySelector('[data-storage-details]');
  const fields = ['Архив', 'microSD', 'Карта', 'Запись на карту', 'Записано на SD', 'Потеряно копий SD',
    'Свободно / ёмкость', 'Последняя запись SD', 'LittleFS', 'Резервная история'];
  const values = fields.map(label => {
    const row = document.createElement('div');
    const term = document.createElement('dt');
    const value = document.createElement('dd');
    term.textContent = label;
    row.append(term, value);
    list.append(row);
    return value;
  });
  return station => {
    const storage = station?.storage;
    panel.hidden = !storage;
    if (!storage) return;
    const mode = storage.archive_mode ?? (storage.enabled ? 'littlefs' : 'ram');
    const sd = storage.sd;
    const modeLabel = {sd:'microSD', littlefs:'LittleFS', ram:'RAM'}[mode] ?? '—';
    set(summary, '· ' + modeLabel);
    summary.dataset.tone = sd?.enabled && !['starting','ready'].includes(sd.state) ? 'attention' : '';
    const detected = sd?.detected == null ? '—' : sd.detected ? 'Обнаружена' : 'Не обнаружена';
    const lastWrite = sd?.last_write_uptime_ms;
    const epoch = station.clock?.epoch_ms;
    const writeTime = lastWrite == null ? '—' : epoch ? time(epoch + lastWrite) : metric(lastWrite / 1000, ' с от запуска', 1);
    const labels = [
      modeLabel, sdStates[sd?.state] ?? '—', detected, sd?.enabled ? sd.write_available ? 'Да' : 'Нет' : '—',
      sd?.enabled ? metric(sd.written) : '—', sd?.enabled ? metric(sd.dropped) : '—',
      sd?.total_bytes != null ? `${bytes(sd.free_bytes)} / ${bytes(sd.total_bytes)}` : '—',
      writeTime, archiveStates[storage.archive_mount] ?? '—', storage.enabled ? 'LittleFS и RAM' : 'RAM',
    ];
    labels.forEach((value,i) => set(values[i], value));
  };
}

function canCommand(mode, connection, station, packet, fresh) {
  if (mode === 'mock') return 'Управление недоступно в демо';
  if (connection !== 'connected') return 'Нет соединения со станцией';
  if (!station) return 'Состояние передатчика неизвестно';
  const radio = station.radio;
  if (radio.source !== 'uart' || !radio.transceiver) return 'Радиокоманды недоступны';
  if (Object.values(radio.power ?? {}).some(item=>['applying','confirming','recovering'].includes(item.phase))) {
    return 'Настраивается мощность передатчика';
  }
  if (!radio.tx_armed) return 'TX выключен на станции';
  if (radio.e220_error !== 0 || !radio.command_session_available) return 'Радиомодуль недоступен';
  if (!fresh || radio.last_packet_age_ms == null || !packet.source ||
      packet.source.spacecraft_id !== radio.spacecraft_filter) return 'Нет свежей телеметрии МКА для управления';
  return '';
}

export function mountControlView(commands, mode, canSend) {
  const note = document.querySelector('[data-control-note]');
  const pending = document.querySelector('[data-pending-count]');
  const journal = document.querySelector('[data-command-journal]');
  const journalCount = document.querySelector('[data-journal-count]');
  const journalNote = document.querySelector('[data-journal-note]');
  const linkNodes = new Map([...document.querySelectorAll('[data-link]')].map(el => [el.dataset.link, el]));
  const rows = new Map();
  const renderStorage = mountStorageView();

  function cards(selector, host, init) {
    const template = document.querySelector(selector);
    const target = document.querySelector(host);
    return channels.map(channel => {
      const card = template.content.firstElementChild.cloneNode(true);
      target.append(card);
      return init(card, channel);
    });
  }

  const transistors = cards('#transistor-card-template', '[data-transistors]', (card, channel) => {
    const title = card.querySelector('[data-title]');
    title.textContent = `Транзистор №${channel}`;
    title.id = `transistor-${channel}`;
    card.setAttribute('aria-labelledby', title.id);
    const toggle = card.querySelector('[data-switch]');
    const feedback = card.querySelector('[data-feedback]');
    const confirmed = card.querySelector('[data-confirmed]');
    feedback.id = `command-feedback-${channel}`;
    confirmed.id = `transistor-state-${channel}`;
    toggle.setAttribute('aria-labelledby', title.id);
    toggle.setAttribute('aria-describedby', `${confirmed.id} ${feedback.id}`);
    toggle.addEventListener('click', () => {
      const target = toggle.getAttribute('aria-checked') === 'true' ? 0 : 1;
      if (toggle.getAttribute('aria-disabled') !== 'true' && canSend(channel, target)) {
        void commands.send(channel, target);
      }
    });
    return {
      toggle, label: toggle.querySelector('[data-switch-label]'), feedback, confirmed,
      reported:card.querySelector('[data-reported]'), ack:card.querySelector('[data-ack]'),
      requested:card.querySelector('[data-requested]'), comparison:card.querySelector('[data-comparison]'),
    };
  });

  function renderJournal(station) {
    const entries = commands.journal;
    journalCount.hidden = !entries.length;
    set(journalCount, entries.length ? String(entries.length) : '');
    set(journalNote, mode === 'mock' ? 'В демо команды не отправляются.' :
      entries.length ? 'Доступные события сеансов. Станция хранит статусы команд в RAM.' : 'Команды ещё не поступали.');
    const keys = new Set(entries.map(entry => entry.key));
    for (const [key, row] of rows) {
      if (!keys.has(key)) {
        row.root.remove();
        rows.delete(key);
      }
    }
    entries.forEach((entry, index) => {
      let row = rows.get(entry.key);
      if (!row) {
        const root = document.createElement('details');
        root.className = 'journal-entry';
        root.innerHTML = '<summary></summary><dl class="card-readings"></dl>';
        const list = root.lastElementChild;
        const values = ['Команда', 'Запрошено', 'Попыток', 'Отправка', 'Подтверждение', 'Сеанс станции', 'ID команды', 'ID ACK', 'Результат'].map(label => {
          const field = document.createElement('div'), term = document.createElement('dt'), value = document.createElement('dd');
          term.textContent = label;
          field.append(term, value);
          list.append(field);
          return value;
        });
        row = {root, summary:root.firstElementChild, values};
        rows.set(entry.key, row);
      }
      const result = statusText(entry);
      set(row.summary, `Транзистор №${entry.channel} · ${states[entry.requested]} · ${result}`);
      ['SET_TRANSISTOR', states[entry.requested], String(entry.attempts), eventTime(entry.sentAt, entry, station),
        eventTime(entry.ackAt, entry, station), String(entry.session), String(entry.id), String(entry.ack ?? '—'),
        entry.actual == null ? result : `${result} · ${states[entry.actual]}`,
      ].forEach((value, i) => set(row.values[i], value));
      if (journal.children[index] !== row.root) journal.insertBefore(row.root, journal.children[index] ?? null);
    });
  }

  return function render({packet, station, connection, fresh, timestamp}) {
    const block = canCommand(mode, connection, station, packet, fresh);
    const radio = station?.radio;
    const startup = radio?.tx_startup;
    const failure = radioErrors[startup?.reason];
    const automatic = startup?.mode === 'automatic';
    const startupLabel = automatic
      ? ['Авто', startupStates[startup.result], failure].filter(Boolean).join(' · ')
      : startup?.mode === 'manual' ? 'Ручной' : '—';
    const pendingCount = commands.pending;
    const reported = {
      web: [connection === 'connected' ? 'Подключено' : connection === 'connecting' ? 'Подключение…' :
        connection === 'reconnecting' ? 'Переподключение…' : connection === 'ended' ? 'Демо завершено' : 'Нет соединения',
        connection === 'connected' ? 'ok' : 'attention'],
      telemetry: [fresh ? 'Данные актуальны' : packet ? 'Данные устарели' : 'Ожидание данных', fresh ? 'ok' : 'attention'],
      control: [block || (pendingCount ? 'Есть команды в ожидании' : 'Радиокоманды доступны'),
        block || pendingCount ? 'attention' : 'ok'],
      last: [packet ? `${time(packet.timestamp_ms)} · ${age(timestamp - packet.timestamp_ms)}` : '—'],
      accepted: [metric(radio?.accepted_packets)], crc: [metric(radio?.crc_errors)], decode: [metric(radio?.decode_errors)],
      exchange: [`${metric(radio?.commands_sent)} / ${metric(radio?.acks_received)}`],
      'last-exchange': [age(radio?.last_exchange_age_ms)],
      'ground-power': [metric(radio?.station_power_dbm, ' dBm')],
      'tx-startup': [startupLabel, failure ? 'attention' : ''],
      'radio-init': [radio?.transceiver ? radio.e220_error
        ? radioErrors[radio.e220_error_name] ?? 'Ошибка E220'
        : radio.station_power_dbm != null ? 'Конфигурация подтверждена' : 'Инициализация…'
        : '—', radio?.e220_error ? 'error' : ''],
      'craft-power': [metric(radio?.spacecraft_power_dbm, ' dBm')],
      delivery: [`${metric(radio?.estimated_lost_packets)} / ${metric(radio?.delivery_percent, ' %', 1)}`],
    };
    for (const [key, [label, tone]] of Object.entries(reported)) {
      const el = linkNodes.get(key);
      set(el, label);
      el.dataset.tone = tone ?? '';
    }
    set(note, block || 'Подтверждение приходит от МКА. Состояние из телеметрии показано отдельно.');
    set(pending, pendingCount ? `Ожидание: ${pendingCount}` : '');
    channels.forEach((channel, index) => {
      const card = transistors[index], command = commands.status(channel);
      const ack = commands.confirmation(channel, packet);
      const reading = reconcile(channel, packet, ack, fresh);
      const chip = reading.confirmed == null ? 'Неизвестно' : states[reading.confirmed];
      set(card.confirmed, chip);
      card.confirmed.dataset.tone = !fresh ? 'attention' : reading.confirmed === 1 ? 'ok' : '';
      set(card.reported, reading.reported == null ? '—' : states[reading.reported] + (fresh ? '' : ' · устарело'));
      set(card.ack, ack ? `${states[ack.actual]} · ${eventTime(ack.ackAt, ack, station)}` : '—');
      set(card.requested, command ? states[command.requested] : '—');
      const feedback = statusText(command);
      set(card.feedback, feedback);
      card.feedback.dataset.tone = ['timeout','rejected','error','unknown','mismatch'].includes(command?.status) ? 'error' :
        commands.busy(channel) ? 'attention' : command?.status === 'executed' ? 'ok' : '';
      const comparison = reading.comparison === 'waiting' ? 'Ожидается телеметрия после ACK' :
        reading.comparison === 'different' ? 'Новая телеметрия отличается от ACK' : '';
      set(card.comparison, comparison);
      card.comparison.hidden = !comparison;
      card.comparison.dataset.tone = comparison ? 'attention' : '';
      card.toggle.setAttribute('aria-checked', String(reading.confirmed === 1));
      card.toggle.setAttribute('aria-disabled', String(!!block || reading.confirmed == null || commands.busy(channel)));
      card.toggle.dataset.unknown = String(reading.confirmed == null);
      set(card.label, reading.confirmed == null ? '—' : states[reading.confirmed]);
    });
    renderStorage(station);
    renderJournal(station);
  };
}

export {canCommand};
