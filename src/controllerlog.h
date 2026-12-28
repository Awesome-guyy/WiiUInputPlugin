#pragma once
// Debug: records what a game does with the controller library, to find out why some games
// disconnect Wii Remotes. Written to the SD card when the plugin settings are opened.
#include <cstdint>
#include <string>

constexpr int CTL_NONE = -999;      // "no value" for the arguments below

void CtlReset(uint64_t titleId);    // call when a game starts, and with 0 when it closes

// Records a call. The same call from the same place is only counted.
// "what" must stay valid, "caller" is __builtin_return_address(0) or nullptr.
void CtlCall(const char *what, int a = CTL_NONE, int b = CTL_NONE, int c = CTL_NONE, const void *caller = nullptr);

void CtlLibraryStarted();           // WPAD is ready to use

// Notes when a controller connects or disconnects. Call it about once per frame.
void CtlWatch();

// Test: ignore the game's attempts to disconnect or turn off Wii Remotes
void CtlBlockDisconnects(bool block);

std::string CtlStatus();            // one line for the config menu
bool CtlSave(const char *path, const std::string &settings);
