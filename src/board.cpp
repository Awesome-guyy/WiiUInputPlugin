#include "board.h"
#include <algorithm>
#include <cmath>

constexpr float PI = 3.14159265f;
constexpr double STEP_ON_KG = 10.0, STEP_OFF_KG = 5.0;
constexpr float CENTER_SECONDS = 0.8f;          // stand still for this long after stepping on
constexpr float CENTER_GIVE_UP_SECONDS = 5.0f;  // for those who can't stand still
constexpr float CENTER_TOLERANCE = 0.12f;
constexpr float SMOOTH_SECONDS = 0.08f;

// Shares of the weight, measured with a real player: standing still wobbles by up to 0.05 left/right and
// 0.1 forward/back, a comfortable lean reaches about 0.65 and 0.45
constexpr float DEAD_LEAN_X = 0.08f, FULL_LEAN_X = 0.60f;
constexpr float DEAD_LEAN_Y = 0.12f, FULL_LEAN_Y = 0.45f;
constexpr float RECENTER_SECONDS = 10.0f;       // the middle slowly follows small changes of the posture
constexpr double ONE_FOOT_SHARE = 0.75;         // less than this part of the full weight
constexpr float CURVE = 1.3f;                   // more than 1: small leans are easier to control

constexpr float TURNS_PER_SECOND = 120.0f / 360.0f;
constexpr float MAX_TILT = 35.0f / 360.0f;

// Smooth style
constexpr float SMOOTH_DEAD_X = 0.10f, SMOOTH_DEAD_Y = 0.16f;
constexpr float SMOOTH_FULL = 1.8f;             // full speed at this many times the dead zone
constexpr float SMOOTH_SPEED = 90.0f / 360.0f;
constexpr float SMOOTH_EASE_SECONDS = 0.15f;    // how softly it starts and stops
constexpr float SMOOTH_MAX_TILT = 60.0f / 360.0f;
constexpr float TILT_PER_SECOND = 120.0f / 360.0f;

static bool standing, centered;
static float standTime, centerTime, centerRefX, centerRefY, centerX, centerY, smoothX, smoothY;
static double centerRefTotal;
static float strength = 1.0f;
static bool smoothStyle;
static float speedX, speedY;                    // smooth style: current speed, -1 to 1
static float yaw, pitch, pitchOffset;           // in turns
static bool flipX, flipY;
static BoardMotion motion;

static float Shape(float lean, float dead, float full) {
    const float size = std::clamp((std::fabs(lean) - dead) / (full - dead), 0.0f, 1.0f);
    return std::copysign(std::pow(size, CURVE), lean);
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
    speedX = speedY = 0.0f;
    yaw = pitch = pitchOffset = smoothX = smoothY = 0.0f;
    motion = {};
    WriteMotion(0.0f, 0.0f);
}

void BoardSetFlip(bool leftRight, bool forwardBack) {
    flipX = leftRight;
    flipY = forwardBack;
}

void BoardSetSmooth(bool smooth) {
    smoothStyle = smooth;
}

void BoardSetStrength(float factor) {
    strength = factor;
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
        speedX = speedY = 0.0f;
        motion.leanX = motion.leanY = 0.0f;
        return;
    }

    const float x = (float) ((w[BOARD_TOP_RIGHT] + w[BOARD_BOTTOM_RIGHT] - w[BOARD_TOP_LEFT] - w[BOARD_BOTTOM_LEFT]) / total);
    const float y = (float) ((w[BOARD_TOP_RIGHT] + w[BOARD_TOP_LEFT] - w[BOARD_BOTTOM_RIGHT] - w[BOARD_BOTTOM_LEFT]) / total);
    if (!standing) {
        standing = true;
        centered = false;
        standTime = centerTime = 0.0f;
        smoothX = x;
        smoothY = y;
    }
    const float follow = 1.0f - std::exp(-seconds / SMOOTH_SECONDS);
    smoothX += (x - smoothX) * follow;
    smoothY += (y - smoothY) * follow;

    if (!centered) {
        // Nobody stands exactly in the middle, so "straight" is how the player stands once both feet are on
        standTime += seconds;
        const bool steady = std::fabs(smoothX - centerRefX) < CENTER_TOLERANCE && std::fabs(smoothY - centerRefY) < CENTER_TOLERANCE
                         && std::fabs(total - centerRefTotal) < 0.1 * total;
        if (centerTime == 0.0f || (!steady && standTime < CENTER_GIVE_UP_SECONDS)) {
            centerRefX = centerX = smoothX;
            centerRefY = centerY = smoothY;
            centerRefTotal = total;
            centerTime = 0.0f;
        }
        centerTime += std::max(seconds, 0.001f);
        const float weight = std::min(seconds / centerTime, 1.0f);      // average since then
        centerX += (smoothX - centerX) * weight;
        centerY += (smoothY - centerY) * weight;
        if (centerTime < CENTER_SECONDS) return;
        centered = motion.active = true;
        pitch = 0.0f;
    }

    const float leanX = smoothX - centerX, leanY = smoothY - centerY;
    if (smoothStyle) {
        // The direction of the lean counts, not how far it goes
        const float x = leanX / SMOOTH_DEAD_X, y = leanY / SMOOTH_DEAD_Y;
        const float size = std::sqrt(x * x + y * y);
        const float t = std::clamp((size - 1.0f) / (SMOOTH_FULL - 1.0f), 0.0f, 1.0f);
        const float speed = t * t * (3.0f - 2.0f * t);
        motion.leanX = size > 1.0f ? x / size * speed : 0.0f;
        motion.leanY = size > 1.0f ? y / size * speed : 0.0f;
    } else {
        motion.leanX = Shape(leanX, DEAD_LEAN_X, FULL_LEAN_X);
        motion.leanY = Shape(leanY, DEAD_LEAN_Y, FULL_LEAN_Y);
    }
    // One foot is off the board: the player is stepping off or on again, not leaning
    if (total < ONE_FOOT_SHARE * centerRefTotal) motion.leanX = motion.leanY = 0.0f;
    else if (motion.leanX == 0.0f && motion.leanY == 0.0f) {
        const float slow = 1.0f - std::exp(-seconds / RECENTER_SECONDS);
        centerX += leanX * slow;
        centerY += leanY * slow;
    }

    // Right-handed: turning right and looking down are both negative
    const float signX = flipX ? 1.0f : -1.0f, signY = flipY ? 1.0f : -1.0f;
    float yawSpeed, step;
    if (smoothStyle) {
        const float ease = 1.0f - std::exp(-seconds / SMOOTH_EASE_SECONDS);
        speedX += (motion.leanX - speedX) * ease;
        speedY += (motion.leanY - speedY) * ease;
        yawSpeed = signX * speedX * SMOOTH_SPEED * strength;
        step = std::clamp(pitch + signY * speedY * SMOOTH_SPEED * strength * seconds, -SMOOTH_MAX_TILT, SMOOTH_MAX_TILT) - pitch;
    } else {
        yawSpeed = signX * motion.leanX * TURNS_PER_SECOND * strength;
        const float target = signY * motion.leanY * MAX_TILT * strength;
        step = std::clamp(target - pitch, -TILT_PER_SECOND * seconds, TILT_PER_SECOND * seconds);
    }
    yaw += yawSpeed * seconds;
    pitch += step;
    WriteMotion(seconds > 0.0f ? step / seconds : 0.0f, yawSpeed);
}

void BoardEmpty::Learn(const double (&kg)[BOARD_SENSORS], bool libraryEmpty, float seconds) {
    constexpr float STEADY_SECONDS = 0.5f;
    constexpr double TOLERANCE_KG = 0.5;
    bool steady = libraryEmpty && count > 0;
    for (int i = 0; i < BOARD_SENSORS; ++i) steady = steady && std::fabs(kg[i] - reference[i]) < TOLERANCE_KG;
    if (!steady) {
        for (int i = 0; i < BOARD_SENSORS; ++i) { reference[i] = kg[i]; sum[i] = 0.0; }
        count = libraryEmpty ? 1 : 0;
        for (int i = 0; i < BOARD_SENSORS; ++i) sum[i] = kg[i] * count;
        steadyTime = 0.0f;
        return;
    }
    for (int i = 0; i < BOARD_SENSORS; ++i) sum[i] += kg[i];
    ++count;
    steadyTime += seconds;
    if (steadyTime < STEADY_SECONDS) return;
    for (int i = 0; i < BOARD_SENSORS; ++i) offset[i] = sum[i] / count;
    known = true;
    count = 0;      // start over, in case it changes later
}

void BoardEmpty::Subtract(double (&kg)[BOARD_SENSORS]) const {
    for (int i = 0; i < BOARD_SENSORS; ++i) kg[i] = std::max(kg[i] - offset[i], 0.0);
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
