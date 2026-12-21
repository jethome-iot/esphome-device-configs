# mqtt

A copy of upstream's `mqtt` component, the MQTT client. `MQTTClientComponent` holds its
`MQTTBackendESP32` by value, and that class is `final`, so how the client's connections close and
where its inbound events keep their data cannot be changed from outside (#378, #456). Listing
`mqtt` in `external_components` shadows the copy that ships with ESPHome; the JXD devices do so in
`packages/features/mqtt.yaml`. The configuration is upstream's, and every change to it is listed
below.

## Source

ESPHome 2026.11.3, the version this repository pins (`requirements.txt`):
<https://github.com/esphome/esphome/tree/2026.11.3/esphome/components/mqtt>, tag commit
`f8a417f03cf2f160e79df368782e69294d34527e`. The files as copied, byte for byte:

| File | SHA-256 |
| --- | --- |
| `__init__.py` | `b09a50bcbdc226612e825ad6360601fd879c31b5a181197b01919aaf8facd13c` |
| `custom_mqtt_device.cpp` | `e7ef4b88f125efab5ae94aaf59a5c5165ecbdb1cbd90c0bd8837778bab165149` |
| `custom_mqtt_device.h` | `b8d86b57de51d0ba9e7e8774ab24f1a17638d4ab281fd9e5acbeada317f3f1a8` |
| `mqtt_alarm_control_panel.cpp` | `53aedfdc6b420f6f51d7aade2ad7deb01f16cc39e685fa9cd70a9f292ac1d47e` |
| `mqtt_alarm_control_panel.h` | `dcb1c2068b6b0d5d28225904136e606e63edf609c11976d240e4d01a347ef5b3` |
| `mqtt_backend.h` | `67f6d6949e590341e93642d6132231abb0dbf863517bec36fe2736864e0805df` |
| `mqtt_backend_esp32.cpp` | `f7891841d5a790aab1164c4a32974d8ae39ba01caedf199c903f6f4f058008bc` |
| `mqtt_backend_esp32.h` | `df48c13e5f0ce64399f9492ddae948ea2c0352bd17532c01a06523f72d55d986` |
| `mqtt_backend_esp8266.h` | `321eeddcbf3eb49ea02ba16c6d2e492c8788260665c4d9d87f3e014b74ae9894` |
| `mqtt_backend_libretiny.h` | `0b3a211d70048bd7d2b357f212667334c8860f346c5302d18313e5c105ad20b1` |
| `mqtt_binary_sensor.cpp` | `2517406038fafe23da0f3a04a8d2c3773318e4d561360f80aab5f0033b87a3ad` |
| `mqtt_binary_sensor.h` | `58f2b89a30eedf1eacabe6c2bb476a45fa8c601b1979e01104f525cc4ec39049` |
| `mqtt_button.cpp` | `2e4ae25dd320b6641534317c445150bd9da64e8c3f85895883da74687974de19` |
| `mqtt_button.h` | `7b76d00441d55b00042a8f1c047939facfbdd39b7ee3977a20fa4bbbaca38b00` |
| `mqtt_client.cpp` | `bddf6c8f8fce3a152b73111c240a582f1566ba8d231e5754dca3ba74caa47cf5` |
| `mqtt_client.h` | `30d19634b8c415ecda1f9ec81ba7971d6828fad0cae762a718c4e313d42ac6d3` |
| `mqtt_climate.cpp` | `d5890d4a1a8ee7f5416c8c0bc3fd54c758c9a38e6a81a68dd02bcb9710b1cbb4` |
| `mqtt_climate.h` | `6c0b6acac1f22e2a10ae7400060d1ff13abfbc263b6dcc49c983e6c8b61473a1` |
| `mqtt_component.cpp` | `2ebbf9d6431b9e56b64d31516e4a935109984dc1a9f331e1750773ed9ac46659` |
| `mqtt_component.h` | `57640d59f31c081dcd1d646a231c77949fdac81d522d06f08cb2a14cca8d57a5` |
| `mqtt_const.h` | `c76284b4318e1c1902af678311e7e9b723707e16af44d91410c03a708b5dab96` |
| `mqtt_cover.cpp` | `fd767d2487546cc57591db4301e96c8da112f1984d8c85ae9982a17c24f287fc` |
| `mqtt_cover.h` | `34b09405ff66db07c8e855804d38c6e4d23fa9c2aa9aeb940e768324acf87e1d` |
| `mqtt_date.cpp` | `d9076fc62d436cd4de055f4743d39e3470a0e6cc72003df7204281200340a67d` |
| `mqtt_date.h` | `e72568be39d2dfb87bc7101247580385497b261df7c69b076232ab3d7fa9e9a5` |
| `mqtt_datetime.cpp` | `ce81cd9dfa0707d693cd29da818ad2f357248202a86304667d5ccffd515f33f6` |
| `mqtt_datetime.h` | `89988e08d06b5eaf33c11188bcf2cecbc8188fbf0fea9d329379f2695e0998f4` |
| `mqtt_event.cpp` | `718e643e839201b5df6ec4b2d503a593e0ad47ea85d101874c3c86f1f17255f8` |
| `mqtt_event.h` | `0bd2fa83a3577a52eb5d1dcc3147faef0f3038e73b813e6ea2611462f0e99c55` |
| `mqtt_fan.cpp` | `d5b63bac7c95fb27733f5986ef6deb35010e7e1303370d672a1546eb2440eee6` |
| `mqtt_fan.h` | `a693ed07e3449a150e1edb4479d67a29fa2d1425c82a090275f47b67dd58eaf1` |
| `mqtt_light.cpp` | `9b578fbeec6af3546a66da557a18ad83c06e70edba0ff62d3f1d3cf41a66a67d` |
| `mqtt_light.h` | `ee4b8aa8f20c58d12303362309b9b7d912067804be6eca56f6964cb509b95a77` |
| `mqtt_lock.cpp` | `c0edf6fcb2aa12c82a0b21b2188d7986fa8fc244d59329458e5b0a9a9ebc7649` |
| `mqtt_lock.h` | `6e8a7997d49dbd31375901212364a0d48bf7a8c2f5facb40866e8c0238961815` |
| `mqtt_number.cpp` | `a3af91b1a613607d5a22a2daa2d728ea93d63f60c56293311c10692ad250cdb2` |
| `mqtt_number.h` | `e53ec7a9792734ca809a68e1d252be3884ed06e3821c15645c83ed0d15a26229` |
| `mqtt_select.cpp` | `dedc15316765bffd52bf30b3d009662f8e390f6691608ffddbd3fe7de070e302` |
| `mqtt_select.h` | `47d52deb62dbcb428c24c5afbe1ddaa5bce6df3784335200ea62166ebeac4fc4` |
| `mqtt_sensor.cpp` | `78db8c557baf7140211bd9926eaff56d5fb7426ebcc1c3ce6a539a8d2e6a71fb` |
| `mqtt_sensor.h` | `9c61fb9968a9108d6ecf5ad21ff21f887054c9beb5adb92b800bda4b0c44424e` |
| `mqtt_subscription_fingerprint.h` | `22fb17da7a79336f67995426b832b371f53978465927ce82d14f9099b1a71203` |
| `mqtt_switch.cpp` | `4326ff33b0a0e2e017fc49b56da94292cce8db7c3bc26210b84cd80d8252928c` |
| `mqtt_switch.h` | `343ecf809ea6fb60711bf1b2ff96b65b6faf61f68f7edfd094e3e4f2598012a8` |
| `mqtt_text.cpp` | `97b2066201ac9e57958c590b8db91609d3b2b7dc2a63fc4bfd1c9e22112a787f` |
| `mqtt_text.h` | `a7835a65f8fb3d2742709387b56d0c5ea8e395a83b659bbec3cec830a190fc86` |
| `mqtt_text_sensor.cpp` | `25f7d9280092b3944d2df3edd940ade754af09a7b2953a535667c41f32825576` |
| `mqtt_text_sensor.h` | `aee646cfd4579fe48e71b1437b42dedeaa1a31cbadbbf1696f77e0a2036a7155` |
| `mqtt_time.cpp` | `dcad6d321ea6a5cc87d9dd15e17f8823e69c37bc5c306ea5a9e36d5f72165eda` |
| `mqtt_time.h` | `cb3d07fdc8cbcc2c3e5f5efd60f2283e874178d8573a7e833dde97a14ce5dd99` |
| `mqtt_topic_match.h` | `920054e0cdf64e073a3597282070569b7b84596828962b95619e88ec35ef544d` |
| `mqtt_update.cpp` | `882de41fb4fb2b212ae3d5078d8e8b099faed6788ecfc2cf8858bee7e39dff1d` |
| `mqtt_update.h` | `ca356900c760bc146bc651972d239b71a15a5d6b910bc20e7fecde4f00e952d8` |
| `mqtt_valve.cpp` | `17ff59f573b61084f8f4a9eff2e91c0fdde28d1c0bff53a042200c4399adead1` |
| `mqtt_valve.h` | `6aed02d20431966a4831b2f6a0b1eca61abd4f935fac01df1252469a2cc404a1` |

Every hunk that differs from these is marked `JetHome:`. `scripts/vendored-diff.py mqtt` prints
the whole patch against the installed ESPHome, and its `--check` fails on an unmarked hunk.

## Changes

- **The TCP transport closes with a reset** (#378). `initialize_()` hands esp-mqtt the transport of
  `mqtt_reset_transport.cpp`, esp-mqtt's own TCP transport wrapped so that `SO_LINGER {1, 0}` is
  set on its socket once it connects; `__init__.py` turns on `CONFIG_LWIP_SO_LINGER`, which lwIP
  needs for that.
  - A connection the client drops behind a broker that stopped reading then gives back its unsent
    data and its lwIP PCB at once. Closed the usual way, it waits in FIN_WAIT_1 behind the broker's
    zero window: every probe the broker answers resets lwIP's count, so `TCP_MAXRTX` never ends
    it, and it goes only when lwIP's pool of 16 needs the room.
  - Every close is a reset, so a DISCONNECT still queued is lost and the broker may publish the
    will.
  - esp-mqtt reads a failure's errno and esp-tls error from the transport it holds. The wrapper has
    no store for them, so its error line says `0x103` and `-1`; the wrapper logs the socket's errno
    itself (`Socket … failed`).
  - A failed `esp_mqtt_client_init()` destroys a transport it was given on some paths and not on
    others; `reset_transport_settle()` frees it on the others.
  - The TLS and WebSocket transports are upstream's.
- **An inbound event's copy answers no room instead of aborting** (#456, #378). Upstream's `Event`
  copies the topic into a `std::string` and the data into a `std::vector`, in the ESP-IDF MQTT
  task; built without exceptions, a copy that finds no room aborts the device. The copy now goes in
  `InboundText` (`mqtt_inbound.h`): one block through `RAMAllocator`, PSRAM first and internal RAM
  when there is none, which answers `nullptr` when neither has room.
  - `Event::populate()` returns false for a message it could not copy and makes the event one the
    loop passes over (`MQTT_EVENT_ANY`). `queue_inbound()` still queues it, so the pool's free
    list keeps a single producer, and counts it in the drops `loop()` logs. A message that comes
    as two events and loses one is then joined by offset alone, as one whose event the full pool
    drops is (#367).
  - The block is kept for the next event, as upstream keeps the vector's capacity, so a burst of
    retained messages leaves its copies in the pool's events: in PSRAM, not in internal RAM. An
    event with no topic and a byte or two of data, such as a SUBACK, fits inline and allocates
    nothing.
  - `tests/components/mqtt` builds `mqtt_inbound.h` on the host; the rest of the change is
    ESP-IDF's.
