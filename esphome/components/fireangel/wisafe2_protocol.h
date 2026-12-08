#pragma once

#include <cstdint>

// Wire format of the WiSafe2 mesh protocol used by FireAngel smoke/heat/CO alarms, reverse
// engineered by the Tho85/ws2mqtt project (https://github.com/Tho85/ws2mqtt). Pure wire-format
// data only - framing (escape/unescape, frame boundaries) lives in wisafe2_framing.h, and the
// state machine that uses these lives in the hub.

namespace esphome::fireangel {

// Every frame ends with this literal byte, which is never itself escaped.
static constexpr uint8_t WISAFE2_STOP_BYTE = 0x7E;

// Byte-stuffing escape bytes (see wisafe2_framing.h).
static constexpr uint8_t WISAFE2_ESCAPE_BYTE = 0x7D;
static constexpr uint8_t WISAFE2_ESCAPED_ESCAPE_BYTE = 0x02;
static constexpr uint8_t WISAFE2_ESCAPED_STOP_BYTE = 0x01;

static constexpr uint8_t WISAFE2_DEVICE_TYPE_CO = 0x41;
static constexpr uint8_t WISAFE2_DEVICE_TYPE_SMOKE = 0x81;
static constexpr uint8_t WISAFE2_DEVICE_TYPE_HEAT = 0x82;
static constexpr uint8_t WISAFE2_DEVICE_TYPE_ALL = 0xFF;

static constexpr uint16_t WISAFE2_MODEL_WST630 = 0x0311;
static constexpr uint16_t WISAFE2_MODEL_W2CO10X = 0x0378;
static constexpr uint16_t WISAFE2_MODEL_FP1720W2R = 0x0411;
static constexpr uint16_t WISAFE2_MODEL_ST630DE = 0x047C;
static constexpr uint16_t WISAFE2_MODEL_W2SVP630 = 0x04C3;
static constexpr uint16_t WISAFE2_MODEL_FP2620W2 = 0x08ED;

// Command bytes. Plain constants rather than an enum class: they're compared directly against
// raw bytes read off the wire, and several are legitimately reused between an incoming event and
// an outgoing request of the same shape (SPI_TX_EVENT_BUTTON reuses SPI_RX_EVENT_BUTTON's value).
static constexpr uint8_t WISAFE2_CMD_REQUEST_WELCOME = 0x41;
// The radio module's reply after it takes a command from the gateway.
static constexpr uint8_t WISAFE2_CMD_ACK = 0x46;
static constexpr uint8_t WISAFE2_CMD_EVENT_ALARM = 0x50;
static constexpr uint8_t WISAFE2_CMD_EVENT_ALARM_OFF = 0x51;
// Silences sounding alarms; also received when an alarm on the network is silenced. From the
// C19HOP WiSafe2-to-HomeAssistant-Bridge project.
static constexpr uint8_t WISAFE2_CMD_SILENCE = 0x61;
static constexpr uint8_t WISAFE2_CMD_EVENT_BUTTON = 0x70;
static constexpr uint8_t WISAFE2_CMD_ERROR = 0x71;
static constexpr uint8_t WISAFE2_CMD_RESPONSE_WELCOME = 0x91;
static constexpr uint8_t WISAFE2_CMD_DIAGNOSTIC_DETAILS_REMOTE_ID = 0xC4;
static constexpr uint8_t WISAFE2_CMD_DIAGNOSTIC_REQUEST = 0xD1;
static constexpr uint8_t WISAFE2_CMD_DIAGNOSTIC_RESPONSE = 0xD2;
static constexpr uint8_t WISAFE2_CMD_DIAGNOSTIC_DETAILS_REQUEST = 0xD3;
static constexpr uint8_t WISAFE2_CMD_DIAGNOSTIC_DETAILS_RESPONSE = 0xD4;

// Alarm groups a WISAFE2_CMD_SILENCE frame silences: the smoke group (smoke and heat alarms) or
// the CO group.
static constexpr uint8_t WISAFE2_SILENCE_GROUP_SMOKE = 0x80;
static constexpr uint8_t WISAFE2_SILENCE_GROUP_CO = 0x40;

// Error flags carried by WISAFE2_CMD_ERROR.
static constexpr uint8_t WISAFE2_ERROR_FLAG_GENERIC = 0x02;
static constexpr uint8_t WISAFE2_ERROR_FLAG_DOCKED = 0x04;
static constexpr uint8_t WISAFE2_ERROR_FLAG_SENSOR_BATTERY = 0x08;
static constexpr uint8_t WISAFE2_ERROR_FLAG_RADIO_MODULE_BATTERY = 0x20;

// Diagnostic-details subtypes carried by WISAFE2_CMD_DIAGNOSTIC_DETAILS_REQUEST/_RESPONSE.
static constexpr uint8_t WISAFE2_DIAG_UPDATE_SIDMAP = 0x03;
static constexpr uint8_t WISAFE2_DIAG_REMOTE_STATUS = 0x06;
static constexpr uint8_t WISAFE2_DIAG_NEW_DEVICE = 0x09;
// Sub-subtypes of WISAFE2_DIAG_REMOTE_STATUS.
static constexpr uint8_t WISAFE2_DIAG_REMOTE_STATUS_STATE = 0x00;
static constexpr uint8_t WISAFE2_DIAG_REMOTE_STATUS_ID = 0x01;

// Mesh slot id (sid) value meaning "not connected to the mesh" - returned by a diagnostic
// response when the radio module itself has no uplink yet.
static constexpr uint8_t WISAFE2_SID_NOT_CONNECTED = 0x40;

// 24-bit device IDs are stored little-endian as three bytes rather than a bitfield, to avoid
// depending on implementation-defined bitfield layout inside a packed struct.
inline uint32_t wisafe2_read_device_id(const uint8_t *bytes) {
  return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16);
}
inline void wisafe2_write_device_id(uint8_t *bytes, uint32_t device_id) {
  bytes[0] = static_cast<uint8_t>(device_id);
  bytes[1] = static_cast<uint8_t>(device_id >> 8);
  bytes[2] = static_cast<uint8_t>(device_id >> 16);
}

// Incoming: a device detected an alarm condition (cmd == WISAFE2_CMD_EVENT_ALARM).
struct WiSafe2EventAlarm {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint8_t unknown;
  uint8_t sid;
  uint8_t seq;
  uint8_t stop;
} __attribute__((packed));

// Incoming: a device's alarm condition cleared (cmd == WISAFE2_CMD_EVENT_ALARM_OFF).
struct WiSafe2EventAlarmOff {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint8_t sid;
  uint8_t seq;
  uint8_t stop;
} __attribute__((packed));

// Incoming: a device's test button was pressed (cmd == WISAFE2_CMD_EVENT_BUTTON).
struct WiSafe2EventButtonIn {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint8_t unknown;
  uint16_t model;
  uint8_t sid;
  uint8_t seq;
  uint8_t stop;
} __attribute__((packed));

// Outgoing: start a real alarm on every device of one type (cmd == WISAFE2_CMD_EVENT_ALARM), as
// the C19HOP WiSafe2-to-HomeAssistant-Bridge project's emergency commands do.
struct WiSafe2EventAlarmOut {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint8_t unknown;
  uint8_t stop;
} __attribute__((packed));

// Outgoing: request every device to run its test button event (same cmd value as above, shorter
// payload - the radio module fans this out to the mesh rather than a real device sending it).
struct WiSafe2EventButtonOut {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint8_t unknown;
  uint16_t model;
  uint8_t stop;
} __attribute__((packed));

// Outgoing and incoming: silence the alarms of one group (cmd == WISAFE2_CMD_SILENCE).
struct WiSafe2Silence {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t group;
  uint8_t unknown;
  uint8_t stop;
} __attribute__((packed));

// Incoming: a device reports an error/state bitfield (cmd == WISAFE2_CMD_ERROR).
struct WiSafe2Error {
  uint8_t cmd;
  uint8_t device_id[3];
  uint16_t model;
  uint8_t error_flags;
  uint8_t sid;
  uint8_t seq;
  uint8_t stop;
} __attribute__((packed));

// Outgoing: the gateway's own reply introducing itself as a virtual mesh node (cmd ==
// WISAFE2_CMD_RESPONSE_WELCOME), sent in response to WISAFE2_CMD_REQUEST_WELCOME.
struct WiSafe2Welcome {
  uint8_t cmd;
  uint8_t device_id[3];
  uint16_t model;
  uint8_t device_type;
  uint8_t flags;
  uint16_t firmware;
  uint8_t stop;
} __attribute__((packed));

// Incoming: resolves a mesh slot id to its stable device identity (cmd ==
// WISAFE2_CMD_DIAGNOSTIC_DETAILS_REMOTE_ID), sent unsolicited when a new device joins, or in
// response to a WISAFE2_DIAG_NEW_DEVICE-triggered query.
struct WiSafe2DiagnosticDetailsRemoteId {
  uint8_t cmd;
  uint8_t device_id[3];
  uint8_t device_type;
  uint16_t model;
  uint8_t sid;
  uint8_t seq;
  uint8_t stop;
} __attribute__((packed));

// Incoming: the gateway's own mesh connection state (cmd == WISAFE2_CMD_DIAGNOSTIC_RESPONSE), in
// response to WISAFE2_CMD_DIAGNOSTIC_REQUEST. sid == WISAFE2_SID_NOT_CONNECTED means the gateway
// has no mesh uplink.
struct WiSafe2DiagnosticResponse {
  uint8_t cmd;
  uint8_t battery1;
  uint8_t battery2;
  uint8_t unknown1;
  uint8_t rssi;
  uint8_t firmware_version;
  uint8_t device_id[3];
  uint8_t flags;
  uint8_t radio_fault_count;
  uint8_t sid;
  uint8_t unknown2;
  uint8_t stop;
} __attribute__((packed));

// Incoming: the 64-bit bitmask of mesh slot ids currently present (cmd ==
// WISAFE2_CMD_DIAGNOSTIC_DETAILS_RESPONSE, subtype == WISAFE2_DIAG_UPDATE_SIDMAP), in response to
// a WISAFE2_DIAG_UPDATE_SIDMAP request.
struct WiSafe2DiagnosticDetailsSidmap {
  uint8_t cmd;
  uint8_t subtype;
  uint64_t sidmap;
  uint8_t stop;
} __attribute__((packed));

// Incoming: per-slot battery/RSSI/error status (cmd == WISAFE2_CMD_DIAGNOSTIC_DETAILS_RESPONSE,
// subtype == WISAFE2_DIAG_REMOTE_STATUS, sub-subtype == WISAFE2_DIAG_REMOTE_STATUS_STATE), in
// response to a WISAFE2_DIAG_REMOTE_STATUS/_STATE request for that sid.
struct WiSafe2DiagnosticDetailsRemoteStatus {
  uint8_t cmd;
  uint8_t subtype;
  uint8_t sid;
  uint8_t battery1;
  uint8_t battery2;
  uint8_t unknown1;
  uint8_t rssi;
  uint8_t firmware_version;
  uint8_t device_id[3];
  uint8_t flags;
  uint8_t radio_fault_count;
  uint8_t stop;
} __attribute__((packed));

// Incoming: announces a device that just joined the mesh at this sid (cmd ==
// WISAFE2_CMD_DIAGNOSTIC_DETAILS_RESPONSE, subtype == WISAFE2_DIAG_NEW_DEVICE), sent
// unsolicited - the hub should follow up with a WISAFE2_DIAG_REMOTE_STATUS/_ID request.
struct WiSafe2DiagnosticDetailsNewDevice {
  uint8_t cmd;
  uint8_t subtype;
  uint8_t sid;
  uint8_t device_id[3];
  uint8_t stop;
} __attribute__((packed));

// Outgoing: request diagnostic details identified by subtype, with 0-2 extra bytes of argument
// (e.g. a target sid and a sub-subtype).
struct WiSafe2DiagnosticDetailsRequest {
  uint8_t cmd;
  uint8_t subtype;
  uint8_t stop;
} __attribute__((packed));

struct WiSafe2DiagnosticDetailsRequest1Arg {
  uint8_t cmd;
  uint8_t subtype;
  uint8_t arg1;
  uint8_t stop;
} __attribute__((packed));

struct WiSafe2DiagnosticDetailsRequest2Arg {
  uint8_t cmd;
  uint8_t subtype;
  uint8_t arg1;
  uint8_t arg2;
  uint8_t stop;
} __attribute__((packed));

}  // namespace esphome::fireangel
