import {requestJSON} from './sources.js?v=power-1';

const levels = [21, 24, 27, 30];
const active = ['applying', 'confirming', 'recovering'];
const phases = {
  discovering: 'Чтение настройки МКА…',
  applying: 'Применение настройки…',
  confirming: 'Проверка связи на новой мощности…',
  recovering: 'Восстановление 21 dBm…',
  applied: 'Настройка подтверждена',
  recovered: 'Связь восстановлена, настройка прочитана',
  unavailable: 'МКА не поддерживает настройку мощности',
  rejected: 'Запрос отклонён',
  error: 'Ошибка настройки',
  unknown: 'Результат не подтверждён',
};
const errors = {
  power_limit: 'Значение выше предела прошивки',
  power_busy: 'Завершается радиооперация. Повторите вручную',
  power_unavailable: 'Настройка сейчас недоступна',
  command_origin: 'Откройте интерфейс с адреса станции',
  bench_confirmation_required: 'Подтвердите проверку питания и допуск стенда',
  configuration_failed: 'Не удалось подтвердить регистр E220',
  spacecraft_rejected: 'МКА отклонил запрос',
  spacecraft_session_changed: 'Сменился сеанс МКА',
  ack_timeout: 'Ответ МКА не получен',
  radio_unavailable: 'Радиомодуль станции недоступен',
  tx_failed: 'Ошибка отправки радиокоманды',
};
const valueText = value => levels.includes(value) ? `${value} dBm` : '—';

export function mountPowerView(config, mode, refresh, redraw) {
  const host = document.querySelector('[data-power-settings]');
  const template = document.querySelector('#power-form-template');
  const forms = [];
  let latest;

  for (const [side, title] of [['station', 'Наземная станция'], ['spacecraft', 'МКА']]) {
    const form = template.content.firstElementChild.cloneNode(true);
    const heading = form.querySelector('h3');
    heading.textContent = title;
    heading.id = `power-${side}`;
    form.setAttribute('aria-labelledby', heading.id);
    const select = form.querySelector('select');
    const consent = form.querySelector('input');
    const fields = {
      side, select, consent, button:form.querySelector('button'),
      confirmed:form.querySelector('[data-power-confirmed]'),
      limit:form.querySelector('[data-power-limit]'), note:form.querySelector('[data-power-note]'),
    };
    const consentRow = consent.closest('label');
    fields.consentRow = consentRow;
    for (const level of levels) select.add(new Option(`${level} dBm`, String(level)));
    select.addEventListener('change', () => {
      fields.edited = true;
      fields.error = '';
      consent.checked = false;
      redraw();
    });
    consent.addEventListener('change', redraw);
    form.addEventListener('submit', async event => {
      event.preventDefault();
      if (fields.button.disabled || fields.submitting || !latest?.station) return;
      const boot = latest.station.boot_id;
      const request = {dbm:Number(select.value), bench_confirmed:consent.checked};
      fields.submitting = true;
      fields.error = '';
      redraw();
      try {
        const reply = await requestJSON(`${config.powerUrl}/${side}/power`, {
          method:'POST',
          headers:{'Content-Type':'application/json','X-MKA-Command':'1'},
          body:JSON.stringify(request),
        }, undefined, 202);
        if (latest?.station && latest.station.boot_id !== boot) {
          fields.error = 'Станция перезапустилась. Результат неизвестен';
        } else if (Number.isSafeInteger(reply?.operation_id) && reply.operation_id > 0) {
          fields.waiting = {id:reply.operation_id, boot, until:Date.now()+10000};
        } else {
          fields.error = 'Станция не вернула номер операции';
        }
      } catch (error) {
        fields.error = errors[error.reason] || 'Ответ станции не получен. Проверьте текущую настройку';
      } finally {
        consent.checked = false;
        fields.submitting = false;
        refresh();
        redraw();
      }
    });
    host.append(form);
    forms.push(fields);
  }

  return function render(model) {
    latest = model;
    const {station, connection, fresh} = model;
    const radio = station?.radio;
    const power = radio?.power;
    for (const field of forms) {
      const view = power?.[field.side];
      if (field.waiting && station) {
        if (station.boot_id !== field.waiting.boot) {
          field.waiting = null;
          field.error = 'Станция перезапустилась. Результат неизвестен';
        } else if (view?.operation_id === field.waiting.id) {
          field.waiting = null;
          field.edited = false;
        } else if (Date.now() >= field.waiting.until) {
          field.waiting = null;
          field.error = 'Операцию не удалось подтвердить';
        }
      }
    }
    const working = forms.some(({submitting, waiting})=>submitting || waiting) ||
      Object.values(power ?? {}).some(item=>active.includes(item.phase));
    for (const field of forms) {
      const {side, button, select, consent, consentRow, confirmed, limit, note} = field;
      const view = power?.[side];
      confirmed.textContent = valueText(view?.confirmed_dbm);
      limit.textContent = valueText(view?.max_dbm);
      for (const option of select.options) option.disabled = !view?.max_dbm || Number(option.value) > view.max_dbm;
      if (!field.edited || select.selectedOptions[0]?.disabled) {
        select.value = String(view?.requested_dbm ?? view?.confirmed_dbm ?? 21);
        if (select.selectedOptions[0]?.disabled && view?.max_dbm) select.value = '21';
      }
      const restricted = Number(select.value) > 21;
      consentRow.hidden = !restricted;
      select.disabled = working || mode === 'mock' || connection !== 'connected' || !view?.max_dbm;
      consent.disabled = select.disabled;
      const unavailable = !radio?.transceiver || radio.e220_error !== 0 ||
        !view?.confirmed_dbm || (side === 'spacecraft' && (!fresh || !radio.tx_armed));
      button.disabled = select.disabled || unavailable || (restricted && !consent.checked);
      const fallback = !view ? 'Ожидание данных станции' : unavailable && side === 'spacecraft'
        ? 'Нужны свежая телеметрия и разрешение передачи' : '';
      note.textContent = field.error || (field.submitting ? 'Отправка запроса…' : field.waiting ? 'Запрос принят…' :
        [phases[view?.phase], errors[view?.reason]].filter(Boolean).join(' · ') || fallback);
      note.dataset.tone = field.error || ['error','unknown','rejected'].includes(view?.phase) ? 'error' : '';
    }
  };
}
