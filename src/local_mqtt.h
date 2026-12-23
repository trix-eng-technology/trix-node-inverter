// Optional second MQTT connection for Home Assistant and consumers of the
// firmware 2.x payload (SolarWeb, CYD). TRIX itself goes through TrixNode.
//
//   <topic>/status        v2 JSON every cfg.lm_interval_s (not retained)
//   <topic>/availability  "online" / "offline" (retained, LWT)
//   homeassistant/sensor/<node>/<id>/config   discovery, when cfg.lm_ha
#pragma once

namespace local_mqtt {

void loop();
bool connected();
void republishDiscovery();  // after a config change

}  // namespace local_mqtt
