#pragma once
// Tells calls made by the system's controller library (padscore) from calls made by the game.
// The library must see the real controllers, or it doesn't read all of their buttons and sticks.
#include <cstdint>
#include <string>

void LibraryFind(uint32_t insideAddress);   // call when the library is loaded, with the address of any of its functions
void LibraryForget();                       // call when a game starts, the library may move
bool LibraryFound();
bool LibraryContains(const void *address);
std::string LibraryRange();                 // for the log
