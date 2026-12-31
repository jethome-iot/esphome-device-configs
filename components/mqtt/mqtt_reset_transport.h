#pragma once
// JetHome: not upstream's. The TCP transport the client hands esp-mqtt, whose socket closes with a
// reset (#378).

#include "esphome/core/defines.h"
#ifdef USE_MQTT
#ifdef USE_ESP32

#include <esp_transport.h>

namespace esphome::mqtt {

/// esp-mqtt's TCP transport, wrapped so that its socket closes with a reset (SO_LINGER {1, 0}). A
/// connection the client drops behind a broker's zero window then gives back its unsent data and
/// its lwIP PCB at once; closed the usual way it keeps them until lwIP's pool needs the room, since
/// a broker that answers the zero-window probes never lets them time out. nullptr when there was
/// no memory for it: esp-mqtt then makes its own.
esp_transport_handle_t reset_transport_create();

/// Called once esp_mqtt_client_init() has returned, with whether it made a client. A failed init
/// destroys the transport on some of its paths and not on others; this frees it on the others.
void reset_transport_settle(bool client_made);

}  // namespace esphome::mqtt

#endif  // USE_ESP32
#endif  // USE_MQTT
