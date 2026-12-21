// The camera light sensor streams into memory all the time it runs and holds
// internal RAM; a secure (TLS) download needs a large free block of internal
// RAM. Anything that opens an https connection holds the camera off for its
// duration: bluetti_camera_hold(true) stops it (waits up to ~3 s), false lets
// it start again once no one holds it. Defined in main.cpp.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
void bluetti_camera_hold(bool on);
// true once the camera was stopped for an update: it stays off (and the SD card
// may not read) until a restart, so a failed update restarts the Tab5.
bool bluetti_camera_stopped(void);
#ifdef __cplusplus
}
struct CamHold {
  CamHold() { bluetti_camera_hold(true); }
  ~CamHold() { bluetti_camera_hold(false); }
};
#endif
