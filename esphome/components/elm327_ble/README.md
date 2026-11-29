# elm327_ble

An ELM327 OBD-II adapter on Bluetooth LE (written for the LELink2, "OBDBLE"), as a driver that
other components send UDS queries through. It knows nothing about any particular car; a
vehicle component (for example a Nissan Leaf decoder) registers its queries and decodes the replies.

What it does:

- Connects through an ESPHome `ble_client`, subscribes to the adapter's characteristic
  (service `0xFFE0`, characteristic `0xFFE1` on the LELink2, one characteristic both ways) and
  sets the ELM327 up: `ATZ ATE0 ATL0 ATS0 ATH1 ATCAF1 ATSP6 ATAT1 ATST64` (ISO 15765-4, 11-bit
  CAN, 500 kbaud, headers on so every CAN frame arrives with its id).
- Every `update_interval` (or `component.update`), sends each registered query: sets the
  request header and flow control (`ATSH`, `ATFCSH`, `ATFCSD300000`, `ATFCSM1`) and the receive
  filter (`ATCRA`) once per ECU, then the request. It reassembles ISO-TP multi-frame replies
  itself and hands each positive reply (PCI stripped, byte 0 = response SID) to the result
  callbacks. Negative responses (`7F`) and adapter errors are logged.
- On `CAN ERROR` it skips the rest of that cycle's queries to the same ECU (it is asleep; other
  ECUs may still answer). A query added with `gate = true` (e.g. a diagnostic session request)
  goes first for its ECU, and no positive reply skips that ECU for the cycle.
- Retries the ELM set-up every 10 s if it failed while the BLE link stays up.

`elm_client.h` has no ESPHome dependencies (ELM line parsing, ISO-TP, the query queue), so it can
be tested on a PC.

## YAML

```yaml
ble_client:
  - mac_address: AA:BB:CC:DD:EE:FF  # the adapter's BLE address
    id: lelink
    auto_connect: true

elm327_ble:
  id: obd
  ble_client_id: lelink
  update_interval: 60s
  # service_uuid: 0xFFE0          # 16-bit GATT UUIDs, LELink2 defaults
  # characteristic_uuid: 0xFFE1
  # command_timeout: 5s           # wait for the '>' prompt
  queries:                        # optional raw queries, logged and shown by raw_response
    - name: lbc_group1
      request_id: 0x79B
      response_id: 0x7BB
      service: "2101"

text_sensor:
  - platform: elm327_ble
    elm327_ble_id: obd
    raw_response:                 # "<query name>=<hex reply>" of every positive reply
      name: "Raw Response"
```

Every reply is logged at DEBUG as `<name> (0x79B->0x7BB 2101): <hex>`.

## C++ API (for vehicle components)

```cpp
elm->add_query(name, request_id, response_id, service, gate);  // before or during setup
elm->add_on_result_callback([](const elm327_ble::Query &q, const std::vector<uint8_t> &data) {});
elm->add_on_cycle_end_callback([](uint32_t replies) {});      // 0 = nothing answered
elm->add_on_disconnect_callback([]() {});
```

Queries with the same `request_id` and `service` are polled once, so several entities can ask
for the same reply. Pass the `Elm327Ble *` to the vehicle component's constructor in its
`to_code`, so it is set before any platform registers a query.
