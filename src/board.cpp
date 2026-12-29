#include "board.h"
#include <algorithm>
#include <cmath>

constexpr float PI = 3.14159265f;
constexpr double STEP_ON_KG = 10.0, STEP_OFF_KG = 5.0;
constexpr float CENTER_SECONDS = 1.0f;          // stand still for this long after stepping on
constexpr float SMOOTH_SECONDS = 0.08f;
constexpr float DEAD_ZONE = 0.15f;              // part of the full lean
constexpr float FULL_LEAN_X = 0.40f;            // share of the weight that has to move for a full lean
constexpr float FULL_LEAN_Y = 0.30f;
constexpr float TURNS_PER_SECOND = 120.0f / 360.0f;
constexpr float MAX_TILT = 35.0f / 360.0f;
constexpr float TILT_PER_SECOND = 120.0f / 360.0f;

static bool standing, centered;
static float centerTime, centerX, centerY, smoothX, smoothY;
static float yaw, pitch, pitchOffset;           // in turns
static bool flipX, flipY;
static BoardMotion motion;

static float Shape(float lean, float full) {
    const float value = std::clamp(lean / full, -1.0f, 1.0f);
    const float size = std::fabs(value);
    if (size <= DEAD_ZONE) return 0.0f;
    return std::copysign((size - DEAD_ZONE) / (1.0f - DEAD_ZONE), value);
}

static void WriteMotion(float pitchSpeed, float yawSpeed) {
    const float p = pitch * 2 * PI, w = yaw * 2 * PI;
    const float sp = std::sin(p), cp = std::cos(p), sy = std::sin(w), cy = std::cos(w);
    // First tilted around its own x axis, then turned around the vertical one
    motion.axisX = {cy, 0.0f, -sy};
    motion.axisY = {sy * sp, cp, cy * sp};
    motion.axisZ = {sy * cp, -sp, cy * cp};
    motion.gyro  = {pitchSpeed, yawSpeed * cp, -yawSpeed * sp};
    motion.angle = {pitch + pitchOffset, yaw, 0.0f};
    motion.acc   = {-motion.axisX.y, -motion.axisY.y, -motion.axisZ.y};    // gravity
}

void BoardReset() {
    standing = centered = false;
    yaw = pitch = pitchOffset = smoothX = smoothY = 0.0f;
    motion = {};
    WriteMotion(0.0f, 0.0f);
}

void BoardSetFlip(bool leftRight, bool forwardBack) {
    flipX = leftRight;
    flipY = forwardBack;
}

void BoardSetAngle(float newPitch, float newYaw) {
    yaw = newYaw;
    pitchOffset = newPitch - pitch;
    WriteMotion(0.0f, 0.0f);
}

BoardMotion BoardGet() {
    return motion;
}

void BoardUpdate(const double (&kg)[BOARD_SENSORS], float seconds) {
    double w[BOARD_SENSORS], total = 0.0;
    for (int i = 0; i < BOARD_SENSORS; ++i) total += w[i] = std::max(kg[i], 0.0);

    if (total < (standing ? STEP_OFF_KG : STEP_ON_KG)) {
        standing = centered = motion.active = false;
        motion.leanX = motion.leanY = 0.0f;
        return;
    }

    const float x = (float) ((w[BOARD_TOP_RIGHT] + w[BOARD_BOTTOM_RIGHT] - w[BOARD_TOP_LEFT] - w[BOARD_BOTTOM_LEFT]) / total);
    const float y = (float) ((w[BOARD_TOP_RIGHT] + w[BOARD_TOP_LEFT] - w[BOARD_BOTTOM_RIGHT] - w[BOARD_BOTTOM_LEFT]) / total);
    if (!standing) {
        standing = true;
        centered = false;
        centerTime = 0.0f;
        smoothX = x;
        smoothY = y;
    }
    const float follow = 1.0f - std::exp(-seconds / SMOOTH_SECONDS);
    smoothX += (x - smoothX) * follow;
    smoothY += (y - smoothY) * follow;

    if (!centered) {
        // Nobody stands exactly in the middle, so the first moment decides what "straight" is
        const float slow = 1.0f - std::exp(-seconds / (CENTER_SECONDS / 4));
        if (centerTime == 0.0f) { centerX = x; centerY = y; }
        centerX += (x - centerX) * slow;
        centerY += (y - centerY) * slow;
        centerTime += seconds;
        if (centerTime < CENTER_SECONDS) return;
        centered = motion.active = true;
        pitch = 0.0f;
    }

    motion.leanX = Shape(smoothX - centerX, FULL_LEAN_X);
    motion.leanY = Shape(smoothY - centerY, FULL_LEAN_Y);

    // Right-handed: turning right and looking down are both negative
    const float yawSpeed = (flipX ? 1.0f : -1.0f) * motion.leanX * TURNS_PER_SECOND;
    const float target   = (flipY ? 1.0f : -1.0f) * motion.leanY * MAX_TILT;
    const float step = std::clamp(target - pitch, -TILT_PER_SECOND * seconds, TILT_PER_SECOND * seconds);
    yaw += yawSpeed * seconds;
    pitch += step;
    WriteMotion(seconds > 0.0f ? step / seconds : 0.0f, yawSpeed);
}

bool BoardRawScale::Convert(const uint16_t (&raw)[BOARD_SENSORS], double (&kg)[BOARD_SENSORS]) {
    constexpr double RAW_PER_KG = 100.0;        // about, it is different for every sensor
    for (int i = 0; i < BOARD_SENSORS; ++i) {
        if (raw[i] == 0) return false;          // no data yet
    }
    for (int i = 0; i < BOARD_SENSORS; ++i) {
        if (empty[i] == 0 || raw[i] < empty[i]) empty[i] = raw[i];
        kg[i] = (raw[i] - empty[i]) / RAW_PER_KG;
    }
    return true;
}

static float Dot(BoardVec a, BoardVec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void GyroCheck::Add(BoardVec gyro, BoardVec angle, BoardVec x, BoardVec y, BoardVec z, float seconds) {
    if (hasLast && seconds > 0.0f && seconds < 0.1f) {
        const float scale = 1.0f / (2 * PI * seconds);
        const float turn[3] = {(Dot(lastZ, y) - Dot(lastY, z)) / 2 * scale,
                               (Dot(lastX, z) - Dot(lastZ, x)) / 2 * scale,
                               (Dot(lastY, x) - Dot(lastX, y)) / 2 * scale};
        const float g[3] = {gyro.x, gyro.y, gyro.z};
        const float a[3] = {angle.x - lastAngle.x, angle.y - lastAngle.y, angle.z - lastAngle.z};
        for (int i = 0; i < 3; ++i) {
            if (std::fabs(g[i]) < 0.05f || std::fabs(a[i]) > 0.25f) continue;   // too slow to tell, or re-centered
            gyroSquared[i]  += g[i] * g[i];
            turned[i]       += turn[i] * g[i];
            angleChanged[i] += a[i] / seconds * g[i];
        }
    }
    lastX = x; lastY = y; lastZ = z; lastAngle = angle;
    hasLast = true;
}

constexpr float ENOUGH_MOTION = 0.5f;

float GyroCheck::GyroFactor(int axis) const {
    return gyroSquared[axis] < ENOUGH_MOTION ? 0.0f : turned[axis] / gyroSquared[axis];
}

float GyroCheck::AngleFactor(int axis) const {
    return gyroSquared[axis] < ENOUGH_MOTION ? 0.0f : angleChanged[axis] / gyroSquared[axis];
}
