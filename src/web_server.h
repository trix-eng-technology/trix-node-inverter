// Local web UI and REST API on port 80. Started once WiFi is up, so the
// TrixNode setup portal (which also needs port 80) can still open on a
// gateway that has never reached its network.
//
//   public     GET /api/auth, POST /api/auth/{setup,login,logout}, the UI files
//   session    everything else under /api
//   elevated   inverter writes, restore, firmware upload, factory reset
#pragma once

namespace web {

void begin();
bool started();

}  // namespace web
