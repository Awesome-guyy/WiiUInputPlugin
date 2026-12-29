#pragma once
// Turns the weight on a Wii Balance Board into motion data for the GamePad. Only maths, no system functions.
//   Leaning left/right turns like turning around with the GamePad, for as long as you lean.
//   Leaning forward/back tilts the GamePad, standing straight brings it back.
// In the smooth style, a lean in any direction moves the view that way at the same speed, like a stick that is
// either pushed or not. The view stays where it is when standing straight.
#include <cstdint>

enum BoardSensor { BOARD_TOP_RIGHT, BOARD_BOTTOM_RIGHT, BOARD_TOP_LEFT, BOARD_BOTTOM_LEFT, BOARD_SENSORS };

struct BoardVec { float x, y, z; };

// Axes: x to the right, y up out of the screen of a GamePad lying flat, z towards the player.
// Turns are right-handed, in full turns (1 = 360 degrees).
struct BoardMotion {
    bool active;                // is someone standing on the board, and is the middle known?
    float leanX, leanY;         // -1 to 1, right and forward are positive
    BoardVec gyro;              // turns per second
    BoardVec angle;             // turns
    BoardVec axisX, axisY, axisZ;
    BoardVec acc;               // in g
};

void BoardReset();
void BoardSetFlip(bool leftRight, bool forwardBack);
void BoardSetSmooth(bool smooth);
void BoardSetStrength(float factor);         // 1 = normal
void BoardUpdate(const double (&kg)[BOARD_SENSORS], float seconds);     // seconds since the last update
BoardMotion BoardGet();

// The game re-centers the gyro
void BoardSetAngle(float pitch, float yaw);

// An empty board does not read 0: every sensor has its own offset, up to 160 kg on a real board.
// This learns the offsets while the board is empty and subtracts them.
struct BoardEmpty {
    double offset[BOARD_SENSORS] = {};
    bool known = false;

    // libraryEmpty: does the system's library say that nobody is on the board?
    void Learn(const double (&kg)[BOARD_SENSORS], bool libraryEmpty, float seconds);
    void Subtract(double (&kg)[BOARD_SENSORS]) const;

private:
    double reference[BOARD_SENSORS] = {}, sum[BOARD_SENSORS] = {};
    int count = 0;
    float steadyTime = 0.0f;
};

// Weight from the sensors' raw values, in case the system's own conversion does not work. Roughly in kg.
// The lowest value seen so far counts as empty, so the board has to be connected before stepping on it.
struct BoardRawScale {
    uint16_t empty[BOARD_SENSORS] = {};
    bool Convert(const uint16_t (&raw)[BOARD_SENSORS], double (&kg)[BOARD_SENSORS]);
};

// Compares the real GamePad's gyro with how its direction really changes, to find out which way each axis counts
struct GyroCheck {
    BoardVec lastX = {}, lastY = {}, lastZ = {}, lastAngle = {};
    bool hasLast = false;
    float gyroSquared[3] = {}, turned[3] = {}, angleChanged[3] = {};

    void Add(BoardVec gyro, BoardVec angle, BoardVec x, BoardVec y, BoardVec z, float seconds);
    float GyroFactor(int axis) const;       // 1 = as described above, -1 = the other way, 0 = not known yet
    float AngleFactor(int axis) const;      // the angle compared to the gyro
};
