#pragma once

#include <ArduinoJson.h>
#include <GroundCommands.h>
#include <GroundPower.h>

namespace mka {
inline void writeCommandStatus(JsonObject json, const CommandStatus& status) {
    json["command_id"] = status.id;
    json["station_session_id"] = status.stationSession;
    if (status.onboardSession) json["spacecraft_session_id"] = status.onboardSession;
    if (status.command.isPower()) {
        json["command"] = status.command.code == getTxPower ? "GET_TX_POWER" :
            status.command.code == confirmTxPower ? "CONFIRM_TX_POWER" : "SET_TX_POWER";
        if (status.command.code != getTxPower) json["requested_dbm"] = status.command.state;
    } else {
        json["command"] = "SET_TRANSISTOR";
        json["channel"] = status.command.channel;
        json["requested_state"] = status.command.state;
    }
    json["status"] = commandPhaseName(status.phase);
    json["attempts"] = status.attempts;
    if (status.attempts) json["sent_uptime_ms"] = status.sentUptimeMs;
    if (status.ackReceived) {
        json["ack_id"] = status.ackId;
        json["ack_uptime_ms"] = status.ackUptimeMs;
    }
    if (status.phase == Phase::Executed) {
        if (status.command.code == getTxPower) {
            json["actual_dbm"] = powerStatusCurrent(status.actual);
            json["max_dbm"] = powerStatusCeiling(status.actual);
        } else if (status.command.isPower()) {
            json["actual_dbm"] = status.actual;
        } else {
            json["actual_state"] = status.actual;
        }
    }
    if (status.failure != CommandFailure::None) json["reason"] = commandFailureName(status.failure);
}
inline void writePowerStatus(JsonObject json, const TxPowerStatus& status) {
    json["phase"] = status.phase;
    if (status.reason) json["reason"] = status.reason;
    if (status.operation) json["operation_id"] = status.operation;
    if (status.requested) json["requested_dbm"] = status.requested;
    if (status.confirmed) json["confirmed_dbm"] = status.confirmed;
    if (status.ceiling) json["max_dbm"] = status.ceiling;
}
}  // namespace mka
