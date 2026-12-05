import {channels, uint32} from './telemetry.js?v=control-4';
import {requestJSON} from './sources.js?v=control-4';

const waiting = ['queued', 'sent', 'awaiting_ack'];
const terminal = ['executed', 'rejected', 'timeout', 'error', 'mismatch'];
const isState = value => value === 0 || value === 1;
const uptime = value => Number.isSafeInteger(value) && value >= 0 ? value : null;
const journalLimit = 32;
const fallbackDelayMs = 2000;
const fallbackTries = 6;
const streamGraceMs = 6000;
const stationLifetimeMs = 24000;
const deadlineMs = stationLifetimeMs + 4000;

export function normalizeCommand(value) {
  if (value?.command !== 'SET_TRANSISTOR' || !channels.includes(value.channel) ||
      !isState(value.requested_state) || !uint32(value.command_id) || !value.command_id ||
      !uint32(value.station_session_id) || !value.station_session_id ||
      !Number.isInteger(value.attempts) || value.attempts < 0 || value.attempts > 3 ||
      ![...waiting, ...terminal.slice(0, -1)].includes(value.status)) return null;
  let {status} = value;
  const craft = uint32(value.spacecraft_session_id) ? value.spacecraft_session_id : null;
  const ack = uint32(value.ack_id) ? value.ack_id : null;
  if (status === 'executed') {
    if (!isState(value.actual_state) || craft === null || ack === null || !value.attempts) return null;
    if (value.requested_state !== value.actual_state) status = 'mismatch';
  }
  return {
    key: `${value.station_session_id}:${value.command_id}`,
    id: value.command_id, session: value.station_session_id, craft, ack,
    channel: value.channel, requested: value.requested_state,
    actual: status === 'executed' ? value.actual_state : null,
    status, attempts: value.attempts, reason: typeof value.reason === 'string' ? value.reason : '',
    sentAt: uptime(value.sent_uptime_ms), ackAt: uptime(value.ack_uptime_ms),
  };
}

function rank(command) {
  // A queued retry follows awaiting_ack for the same attempt.
  return command.status === 'queued' ? (command.attempts ? 3 : 0) : waiting.indexOf(command.status);
}

export function reconcile(channel, packet, command, fresh) {
  const reported = packet?.data.transistors[channel] ?? null;
  if (!fresh) return {reported, confirmed: null, comparison: 'stale'};
  if (command?.status !== 'executed' || !packet?.source || packet.source.session_id !== command.craft) {
    return {reported, confirmed: reported, comparison: null};
  }
  if (reported === null || packet.source.packet_id <= command.ack) {
    return {reported, confirmed: command.actual, comparison: 'waiting'};
  }
  return {reported, confirmed: reported, comparison: reported === command.actual ? 'matched' : 'different'};
}

export function createCommandController(config, update, request = requestJSON, now = Date.now) {
  const journal = new Map(), active = new Map(), last = new Map();
  const controller = new AbortController();
  let boot = null, session = null, stopped = false;

  function adopt(command) {
    if (command.session !== session || !waiting.includes(command.status) || active.has(command.channel) ||
        now() >= command.seenAt + deadlineMs) return;
    if ([...journal.values()].some(entry => entry.session === session && entry.channel === command.channel &&
        entry.id > command.id)) return;
    active.set(command.channel, {
      channel: command.channel, requested: command.requested, key: command.key, id: command.id, session,
      deadline: command.seenAt + deadlineMs, lastEvent: now(), nextPoll: now() + fallbackDelayMs, polls: 0,
    });
    last.set(command.channel, command);
  }

  function record(command) {
    const local = last.get(command.channel);
    const old = journal.get(command.key) ?? (local?.key === command.key && !local.local ? local : null);
    if (old && (old.channel !== command.channel || old.requested !== command.requested ||
        terminal.includes(old.status) || old.attempts > command.attempts ||
        (old.attempts === command.attempts && !terminal.includes(command.status) && rank(old) >= rank(command)))) return;
    command.seenAt = old?.seenAt ?? now();
    journal.set(command.key, command);
    if (journal.size > journalLimit) {
      const oldest = journal.keys().next().value;
      journal.delete(oldest);
    }
    const job = active.get(command.channel);
    if (job?.key === command.key) {
      last.set(command.channel, command);
      job.lastEvent = now();
      if (terminal.includes(command.status)) active.delete(command.channel);
    } else if (!job && local?.local && local.key === command.key && command.session === session &&
        terminal.includes(command.status)) {
      last.set(command.channel, command);
    } else {
      adopt(command);
    }
  }

  function fail(job, status, reason, hold = false) {
    if (active.get(job.channel) !== job) return;
    const previous = last.get(job.channel);
    last.set(job.channel, {...previous, status, reason, requested: job.requested, local: true});
    if (hold) {
      job.uncertain = true;
      job.deadline = now() + deadlineMs;
    } else active.delete(job.channel);
    update();
  }

  function ingest(raw) {
    const command = normalizeCommand(raw);
    if (!stopped && command) {
      record(command);
      update();
    }
  }

  function setStation(nextBoot, nextSession) {
    const newSession = session !== nextSession;
    const changed = boot !== null && (boot !== nextBoot ||
      (session !== null && nextSession !== null && session !== nextSession));
    boot = nextBoot;
    session = nextSession;
    if (changed) {
      for (const [channel, job] of active) {
        last.set(channel, {status: 'unknown', reason: 'station_changed', requested: job.requested, local: true});
      }
      active.clear();
      for (const [channel, entry] of last) if (!entry.local) last.delete(channel);
    }
    if (newSession && session !== null) {
      for (const command of journal.values()) adopt(command);
    }
  }

  async function send(channel, requested) {
    if (stopped || !channels.includes(channel) || !isState(requested) || active.has(channel)) return false;
    const start = now();
    const job = {channel, requested, lastEvent: start, nextPoll: start + fallbackDelayMs,
      deadline: start + deadlineMs, polls: 0, key: null};
    active.set(channel, job);
    last.set(channel, {status: 'submitting', requested, local: true});
    update();
    try {
      const raw = await request(config.commandsUrl, {
        method: 'POST',
        headers: {'Content-Type': 'application/json', 'X-MKA-Command': '1'},
        body: JSON.stringify({command: 'SET_TRANSISTOR', channel, state: requested}),
      }, controller.signal, 202);
      if (stopped || active.get(channel) !== job) return false;
      const command = normalizeCommand(raw);
      if (!command || command.channel !== channel || command.requested !== requested ||
          command.status !== 'queued' || command.attempts !== 0 || (session !== null && command.session !== session)) {
        fail(job, 'unknown', 'invalid_response', true);
        return false;
      }
      record(command);
      job.key = command.key;
      job.session = command.session;
      job.id = command.id;
      const current = journal.get(command.key) ?? command;
      last.set(channel, current);
      if (terminal.includes(current.status)) active.delete(channel);
      update();
      return true;
    } catch (error) {
      if (!stopped) {
        const rejected = [400, 403, 404, 413, 429].includes(error.status) ||
          (error.status === 503 && error.reason === 'radio_unavailable');
        fail(job, rejected ? 'error' : 'unknown', error.reason || 'request_lost', !rejected);
      }
      return false;
    }
  }

  async function poll(job) {
    try {
      const raw = await request(`${config.commandsUrl}/${job.id}?station_session_id=${job.session}`, {}, controller.signal);
      const command = normalizeCommand(raw);
      if (command?.key === job.key && command.channel === job.channel && command.requested === job.requested) ingest(raw);
    } catch (error) {
      if (!stopped && error.status === 404) fail(job, 'unknown', 'unknown_command');
    } finally {
      job.polling = false;
    }
  }

  function tick(streamAvailable) {
    const time = now();
    let next;
    for (const job of active.values()) {
      if (time >= job.deadline) {
        if (job.uncertain) {
          active.delete(job.channel);
          update();
        } else fail(job, 'timeout', 'client_timeout');
      } else if (job.key && job.polls < fallbackTries && time >= job.nextPoll &&
          (!streamAvailable || time - job.lastEvent >= streamGraceMs)) {
        next ??= job;
      }
    }
    if (next && ![...active.values()].some(job => job.polling)) {
      next.polling = true;
      next.polls++;
      next.nextPoll = time + fallbackDelayMs;
      void poll(next);
    }
  }

  return {
    ingest, send, tick, setStation,
    get pending() { return active.size; },
    get journal() { return [...journal.values()].reverse(); },
    busy: channel => active.has(channel),
    status(channel) {
      const current = last.get(channel);
      if (current) return current;
      if (session === null) return undefined;
      return [...journal.values()].reverse().find(entry => entry.channel === channel && entry.session === session);
    },
    confirmation(channel, packet) {
      if (!packet?.source) return null;
      if (session === null) {
        const own = last.get(channel);
        return own?.status === 'executed' && own.craft === packet.source.session_id ? own : null;
      }
      let newest = null;
      for (const entry of journal.values()) {
        if (entry.channel === channel && entry.session === session && entry.status === 'executed' &&
            entry.craft === packet.source.session_id && (!newest || entry.ack > newest.ack)) newest = entry;
      }
      return newest;
    },
    stop() {
      stopped = true;
      controller.abort();
      active.clear();
    },
  };
}
