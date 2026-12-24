#include <Arduino.h>
#include <M5Unified.h>
#include <vector>
#include <algorithm>
#include <math.h>
#include <BleMouse.h>
#include <BLEDevice.h>

// =============================
// 設定
// =============================
const int GRID_SIZE = 5;
const float SPHERE_RADIUS = 100.0f;

const int CANVAS_WIDTH = 200;
const int CANVAS_HEIGHT = 200;

const float CAMERA_Z = SPHERE_RADIUS * 3.0f;
const float FOV = 200.0f;

float sensGain = 0.005f;   // 感度（まずここ上げる）
float SMOOTH = 0.0f;   // 入力の滑らかさ
float FRICTION = 0.75f; // 慣性

float accDX = 0;
float accDY = 0;

bool movementStarted = false;

BleMouse bleMouse("PointingX Core2", "PointingX", 100);

enum Mode : uint8_t { BALL, PAD, ROTARY, JOYSTICK, TRACKPOINT, MODE_COUNT };
Mode mode = BALL;
bool rotaryScrollMode=false;
bool pointerScrollModes[MODE_COUNT] = {};
bool isScrollMode() { return mode==ROTARY ? rotaryScrollMode : pointerScrollModes[mode]; }

uint32_t scrollSentCount=0;
bool padMode = false; // legacy BALL/PAD calculation selector
const char* modeNames[] = {"BALL", "PAD", "ROTARY", "JOYSTICK", "TRACKPOINT"};
float virtualDX=0, virtualDY=0, scrollRemainder=0;
float rotorAngle=-PI/2, lastRotorAngle=0;
bool rotorTracking=false;
float rotaryTurnFromStart=0;
int rotorDirection=0;
uint32_t rotorMotionAt=0;
float stickX=0, stickY=0;
uint32_t lastVirtualUpdate=0;
bool pointTracking=false;
float pointOriginX=0, pointOriginY=0, pointHoldX=0, pointHoldY=0, pointBoost=0;
uint32_t pointHoldAt=0;
void updateVirtualTouch();


bool ballPrecisionActive = false;
constexpr float BALL_FINE_GAIN = 0.75f; // cursor counts per touch pixel
float ballFineDX = 0, ballFineDY = 0;
bool ballPointerMoved = false;
bool pointerGestureCommitted = false;
constexpr uint32_t FINE_INTENT_MS = 160;
constexpr float TAP_JITTER_PX = 7.0f;



float fxX = 160;
float fxY = 120;

float fxPrevX = 160;
float fxPrevY = 120;

float fxPower = 0.0f;
bool  fxTouch = false;

float trailX = 160;
float trailY = 120;

float trailVX = 0;
float trailVY = 0;

bool tapArmed = false;
bool tapClickAllowed=false;
bool suppressSwitchClicks=false;
uint32_t tapStartMs = 0;
int tapStartX = 0;
int tapStartY = 0;

float clickFx = 0.0f;

float tapTravel = 0.0f;


// =============================
// ベクトル
// =============================
struct Vec3 {
  float x, y, z;
  Vec3(float x=0, float y=0, float z=0) : x(x), y(y), z(z) {}
  Vec3 operator+(const Vec3& v) const { return Vec3(x+v.x,y+v.y,z+v.z); }
  Vec3 operator-(const Vec3& v) const { return Vec3(x-v.x,y-v.y,z-v.z); }
  Vec3 operator*(float s) const { return Vec3(x*s,y*s,z*s); }

  void normalize() {
    float m = sqrt(x*x+y*y+z*z);
    if (m > 0) { x/=m; y/=m; z/=m; }
  }
};

struct Vec2 { float x,y; };
Vec3 angularVel = {0,0,0};

float dot(const Vec3& a,const Vec3& b){return a.x*b.x+a.y*b.y+a.z*b.z;}
Vec3 cross(const Vec3& a,const Vec3& b){
  return Vec3(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);
}

// =============================
// Quad構造（★ここが重要）
// =============================
struct Quad {
  int v[4];
  Vec3 center;
  int team;   // 0:透明 1:緑
};

std::vector<Vec3> vertices;
std::vector<Quad> quads;

// ===== 回転（新方式） =====
Vec3 rotAxis = {0, 0, 0};
Vec3 stableAxis = {0,0,0};
int lastTouchX = 0;
int lastTouchY = 0;
bool touching = false;

// =============================
// Canvas
// =============================
M5Canvas canvas(&M5.Display);
M5Canvas padCanvas(&M5.Display);
bool padCanvasReady = false;
struct PadRipple { float x=0, y=0; uint32_t start=0; bool active=false; };
PadRipple padRipples[5];
uint8_t nextRipple = 0;
void addPadRipple(float x, float y) {
  auto &wave = padRipples[nextRipple];
  wave.x=x; wave.y=y-18; wave.start=millis(); wave.active=true;
  nextRipple = (nextRipple + 1) % 5;
}


// =============================
// 球生成
// =============================
void createQuadSphere() {
  vertices.clear();
  quads.clear();

  Vec3 normals[] = {
    {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}
  };

  Vec3 tangents[] = {
    {0,1,0},{0,1,0},{1,0,0},{1,0,0},{1,0,0},{1,0,0}
  };

  int offset = 0;

  for (int f=0; f<6; f++) {
    Vec3 n = normals[f];
    Vec3 t = tangents[f];
    Vec3 b = cross(n,t);

    for(int j=0;j<=GRID_SIZE;j++){
      for(int i=0;i<=GRID_SIZE;i++){
        float u = (float)i/GRID_SIZE*2-1;
        float v = (float)j/GRID_SIZE*2-1;

        Vec3 p = n + t*u + b*v;
        p.normalize();
        vertices.push_back(p*SPHERE_RADIUS);
      }
    }

    for(int j=0;j<GRID_SIZE;j++){
      for(int i=0;i<GRID_SIZE;i++){
        Quad q;

        q.v[0]=offset+j*(GRID_SIZE+1)+i;
        q.v[1]=offset+j*(GRID_SIZE+1)+i+1;
        q.v[2]=offset+(j+1)*(GRID_SIZE+1)+i+1;
        q.v[3]=offset+(j+1)*(GRID_SIZE+1)+i;

        q.center = (vertices[q.v[0]]+
                    vertices[q.v[1]]+
                    vertices[q.v[2]]+
                    vertices[q.v[3]])*0.25f;

        // ★半分だけ緑
        q.team = (f < 3) ? 1 : 0;

        quads.push_back(q);
      }
    }

    offset += (GRID_SIZE+1)*(GRID_SIZE+1);
  }
}

// =============================
// 回転
// =============================
Vec3 rotate(Vec3 v){
  Vec3 axis = rotAxis;
  axis.normalize();

  float angle = sqrt(rotAxis.x*rotAxis.x + rotAxis.y*rotAxis.y + rotAxis.z*rotAxis.z);

  if (angle < 0.0001f) return v;

  float c = cos(angle);
  float s = sin(angle);

  return v * c +
         cross(axis, v) * s +
         axis * dot(axis, v) * (1 - c);
}

// Each touch ID keeps its role until release. A button finger never becomes a pad finger.
constexpr int BUTTON_TOP = 208;
constexpr int PAD_BOTTOM = 200;
uint8_t touchRole[m5::Touch_Class::TOUCH_MAX_POINTS] = {};
int pointerId = -1;
m5::Touch_Class::touch_detail_t pointerTouch{};
bool keyA = false, keyB = false, keyC = false;
bool keyAPressed = false, keyBPressed = false, keyCPressed = false;
float tapMaxDistance = 0;
uint32_t touchCount = 0, rejectedCount = 0;

void collectTouches() {
  bool oldA = keyA, oldB = keyB, oldC = keyC;
  keyA = keyB = keyC = false;
  auto lastPointer = pointerTouch;
  pointerTouch = {};
  pointerTouch.x = lastPointer.x; pointerTouch.y = lastPointer.y;
  lgfx::touch_point_t points[m5::Touch_Class::TOUCH_MAX_POINTS]{};
  // Read once, then convert sensor coordinates to display coordinates once.
  size_t count = M5.Display.getTouchRaw(points, m5::Touch_Class::TOUCH_MAX_POINTS);
  M5.Display.convertRawXY(points, count);
  bool seen[m5::Touch_Class::TOUCH_MAX_POINTS]{};
  for (size_t i = 0; i < count; ++i) {
    auto raw = points[i];
    if (raw.id >= m5::Touch_Class::TOUCH_MAX_POINTS) continue;
    seen[raw.id] = true;
    bool began = !touchRole[raw.id];
    if (began) {
      if (raw.y >= BUTTON_TOP) touchRole[raw.id] = 2 + constrain(raw.x * 3 / 320, 0, 2);
      else if (raw.y < PAD_BOTTOM && pointerId < 0) {
        touchRole[raw.id] = 1; pointerId = raw.id;
        ++touchCount;
      } else touchRole[raw.id] = 5;
    }
    // Roles are assigned on contact start and stay fixed until release.
    keyA |= touchRole[raw.id] == 2;
    keyB |= touchRole[raw.id] == 3;
    keyC |= touchRole[raw.id] == 4;
    if (touchRole[raw.id] == 1 && pointerId == raw.id) {
      pointerTouch.x = raw.x; pointerTouch.y = raw.y; pointerTouch.id = raw.id;
      pointerTouch.state = began ? m5::touch_state_t::touch_begin : m5::touch_state_t::touch;
    }
  }
  // Release by ID presence, rather than enumerating cached touch details.
  for (size_t id = 0; id < m5::Touch_Class::TOUCH_MAX_POINTS; ++id) {
    if (!seen[id]) {
      if (pointerId == (int)id) {
        pointerTouch = lastPointer;
        pointerTouch.state = m5::touch_state_t::touch_end;
        pointerId = -1;
      }
      touchRole[id] = 0;
    }
  }
  keyAPressed = keyA && !oldA; keyBPressed = keyB && !oldB; keyCPressed = keyC && !oldC;
  if ((keyA || keyB || keyC) && !pointerTouch.isPressed()) angularVel = {0,0,0};
}

uint32_t rightPulseUntil = 0;
uint8_t pendingTapClicks = 0;
uint8_t pendingMuteKeys=0;
bool knobMuted=false;
bool rotaryUnmuteRequested=false;
uint32_t lastMuteRequestAt=0;
bool muteRequestSeen=false;
// Short motor pulses are serviced without delaying touch or HID processing.
uint32_t hapticUntil=0, hapticSecondAt=0, hapticLastAt=0;
uint8_t hapticLevel=0;
void stopHaptic() {
  if (hapticLevel) M5.Power.setVibration(0);
  hapticLevel=0; hapticUntil=hapticSecondAt=0;
}
void pulseHaptic(uint8_t level, uint32_t duration, bool doublePulse=false) {
  uint32_t now=millis();
  // Do not let a weaker movement tick truncate a click or mode cue.
  if (hapticLevel>level || (hapticSecondAt && !doublePulse)) return;
  M5.Power.setVibration(level);
  hapticLevel=level; hapticUntil=now+duration; hapticLastAt=now;
  hapticSecondAt=doublePulse ? now+duration+65 : 0;
}
void updateHaptic() {
  uint32_t now=millis();
  if (hapticLevel && (int32_t)(now-hapticUntil)>=0) {
    M5.Power.setVibration(0); hapticLevel=0; hapticUntil=0;
  }
  if (hapticSecondAt && (int32_t)(now-hapticSecondAt)>=0) {
    hapticSecondAt=0; pulseHaptic(150,40);
  }
}
void clickHaptic() { pulseHaptic(190,55); }
void motionHaptic(int dx, int dy, int wheel, int hWheel) {
  static uint32_t lastMotion=0;
  static bool moving=false;
  uint32_t now=millis();
  if (!pointerTouch.isPressed() || (moving && now-lastMotion>220)) moving=false;
  if (wheel || hWheel) {
    if (now-hapticLastAt>=100) pulseHaptic(135,30);
  } else if ((dx || dy) && pointerTouch.isPressed()) {
    if (!moving && now-hapticLastAt>=120) pulseHaptic(110,25);
    moving=true; lastMotion=now;
  }
}

bool queueMuteToggle() {
  uint32_t now=millis();
  if (pendingMuteKeys || (muteRequestSeen && now-lastMuteRequestAt<280)) return false;
  muteRequestSeen=true; lastMuteRequestAt=now; pendingMuteKeys=1;
  return true;
}
int pendingVolumeKeys=0;
uint32_t volumeInputAt=0;
constexpr uint32_t VOLUME_INPUT_TIMEOUT_MS=120;
constexpr int VOLUME_QUEUE_LIMIT=2;
enum class MediaPhase { Idle, Down, Gap };
MediaPhase mediaPhase=MediaPhase::Idle;
uint32_t mediaAt=0;
uint32_t muteFlashAt=0;
uint32_t mediaSendCount=0, mediaReleaseCount=0, lastMediaAt=0;
uint8_t lastMediaKey=0;
void updateMediaReports() {
  uint32_t now=millis();
  bool volumeActive=mode==ROTARY && !rotaryScrollMode && pointerTouch.isPressed()
                    && now-volumeInputAt<VOLUME_INPUT_TIMEOUT_MS;
  if (!volumeActive) {
    pendingVolumeKeys=0;
    rotaryUnmuteRequested=false;
  }
  if (mediaPhase==MediaPhase::Down) {
    if (now-mediaAt>=45 || (!volumeActive && (lastMediaKey==2 || lastMediaKey==4))) { bleMouse.mediaKey(0); ++mediaReleaseCount; mediaPhase=MediaPhase::Gap; mediaAt=now; }
  } else if (mediaPhase==MediaPhase::Gap) {
    if (now-mediaAt>=35) mediaPhase=MediaPhase::Idle;
  } else {
    uint8_t key=0;
    if (pendingMuteKeys) { --pendingMuteKeys; key=1; }
    else if ((rotaryUnmuteRequested || pendingVolumeKeys) && knobMuted) {
      key=1; // explicitly release mute first, keeping volume steps queued
      rotaryUnmuteRequested=false;
    }
    else if (pendingVolumeKeys>0) { --pendingVolumeKeys; key=2; }
    else if (pendingVolumeKeys<0) { ++pendingVolumeKeys; key=4; }
    if (!knobMuted) rotaryUnmuteRequested=false;
    if (key==1) { knobMuted=!knobMuted; muteFlashAt=now; }
    if (key) { ++mediaSendCount; lastMediaKey=key; lastMediaAt=now; bleMouse.mediaKey(key); mediaPhase=MediaPhase::Down; mediaAt=now; }
  }
}
uint32_t inputCount = 0, downCount = 0, upCount = 0;
enum class ClickPhase { Idle, Down, UpGap };
ClickPhase clickPhase = ClickPhase::Idle;
uint32_t clickPhaseAt = 0;
bool leftReported = false;
bool pulseActive(uint32_t until) { return until && (int32_t)(until - millis()) > 0; }
void updateRightClickReport() {
  static bool rightReported=false;
  bool down=pulseActive(rightPulseUntil);
  if (down && !rightReported) { bleMouse.press(MOUSE_RIGHT); clickHaptic(); }
  else if (!down && rightReported) bleMouse.release(MOUSE_RIGHT);
  rightReported=down;
}
void sendClickToPC() {
  if (bleMouse.isConnected() && !keyA && !isScrollMode() && !suppressSwitchClicks && pendingTapClicks < 8) {
    if (mode==ROTARY && !rotaryScrollMode) { if (!queueMuteToggle()) return; }
    else ++pendingTapClicks;
    ++inputCount;
    if (mode==ROTARY && !rotaryScrollMode) clickHaptic();
  }
}
void updateClickReports() {
  uint32_t now = millis();
  if (suppressSwitchClicks) {
    pendingTapClicks=0;
    if (leftReported) { bleMouse.release(MOUSE_LEFT); ++upCount; }
    leftReported=false; clickPhase=ClickPhase::Idle;
    // A deliberate B long press remains a right-click command.
    updateRightClickReport();
    return;
  }
  if (mode==ROTARY && !rotaryScrollMode) {
    if (keyAPressed && queueMuteToggle()) { ++inputCount; clickHaptic(); }
    bleMouse.release(MOUSE_LEFT);
    leftReported=false; clickPhase=ClickPhase::Idle;
    rightPulseUntil=0; updateRightClickReport();
    return;
  }
  if (keyAPressed) {
    ++inputCount;
    if (padMode) addPadRipple(fxX, fxY);
  }
  if (keyA) {
    if (!leftReported) { bleMouse.press(MOUSE_LEFT); leftReported = true; ++downCount; clickHaptic(); }
    clickPhase = ClickPhase::Down;
    clickPhaseAt = now; // retain a short press even after A is released
    pendingTapClicks = 0; // no queued taps during an A drag
  } else if (clickPhase == ClickPhase::Down) {
    if (now - clickPhaseAt >= 70) {
      bleMouse.release(MOUSE_LEFT); leftReported = false; ++upCount;
      clickPhase = ClickPhase::UpGap; clickPhaseAt = now;
    }
  } else if (clickPhase == ClickPhase::UpGap) {
    if (now - clickPhaseAt >= 60) clickPhase = ClickPhase::Idle;
  } else if (pendingTapClicks) {
    --pendingTapClicks;
    bleMouse.press(MOUSE_LEFT); leftReported = true; ++downCount; clickHaptic();
    clickPhase = ClickPhase::Down; clickPhaseAt = now;
  }
  updateRightClickReport();
}
// =============================
// タッチ操作（トラックボール）
// =============================
void updateScrollButton() {
  static bool held=false, longFired=false;
  static uint32_t pressedAt=0;
  static Mode pressedMode=BALL;
  if (mode==ROTARY) { held=false; return; } // rotary keeps its existing B toggle
  if (keyBPressed) { held=true; longFired=false; pressedAt=millis(); pressedMode=mode; }
  if (!held) return;
  if (mode!=pressedMode) { held=false; return; }
  if (keyB && !longFired && millis()-pressedAt>=500) {
    longFired=true;
    rightPulseUntil=millis()+70;
  }
  if (!keyB) {
    if (!longFired) {
      pointerScrollModes[mode]=!pointerScrollModes[mode];
      pulseHaptic(150,40,true);
      // Catch existing inertia when changing what the movement controls.
      angularVel={0,0,0}; ballFineDX=ballFineDY=0;
      virtualDX=virtualDY=0;
      pendingTapClicks=0;
    }
    held=false;
  }
}

void updateTouch(){

  ballFineDX = ballFineDY = 0;
  auto t = pointerTouch;
  // =====================
  // TAP CLICK DETECTOR
  // =====================
  if (t.isPressed()) {

    if (!tapArmed) {
      tapArmed = true;
      tapClickAllowed=!isScrollMode() && !suppressSwitchClicks;
      tapTravel = 0.0f;
      tapMaxDistance = 0;
      ballPointerMoved = false;
      pointerGestureCommitted = mode==ROTARY ? false : keyA;
      rotaryTurnFromStart=0;
      tapStartMs = millis();
      tapStartX = t.x;
      tapStartY = t.y;
    }

    if (isScrollMode() || suppressSwitchClicks) tapClickAllowed=false;
    tapMaxDistance = fmaxf(tapMaxDistance,
      fmaxf(abs(t.x - tapStartX), abs(t.y - tapStartY)));
    // Short taps tolerate jitter; a held finger can still perform tiny adjustments.
    if (mode!=ROTARY && (keyA || tapMaxDistance > TAP_JITTER_PX
        || (millis() - tapStartMs >= FINE_INTENT_MS && tapMaxDistance > 2.0f))) {
      pointerGestureCommitted = true;
    }
  } else {

    if (tapArmed) {

      uint32_t dt = millis() - tapStartMs;

      int moveX = abs(t.x - tapStartX);
      int moveY = abs(t.y - tapStartY);

      if (
          tapClickAllowed && !isScrollMode() && !suppressSwitchClicks &&
          (mode!=BALL || (!ballPointerMoved && !pointerGestureCommitted)) &&
          dt < 450u && (mode!=ROTARY || tapMaxDistance<=10.0f) && (mode < ROTARY || !pointerGestureCommitted) &&
          ((!pointerGestureCommitted) || (dt <= 220u && tapMaxDistance <= 10.0f))
      ) {
        if (padMode && bleMouse.isConnected() && !keyA) addPadRipple(tapStartX, tapStartY);
        sendClickToPC();

        angularVel = {0,0,0};
        clickFx = 1.0f;
      } else {
        ++rejectedCount;
        Serial.printf("TAP REJECT: duration=%lu max=%.1f moved=%d\n", (unsigned long)dt, tapMaxDistance, pointerGestureCommitted);
      }
    }

    tapArmed = false;
  }

  
  

  // =========================
  // TRACKPAD MODE
  // =========================
  if (mode == ROTARY || mode == JOYSTICK || mode == TRACKPOINT) {
    updateVirtualTouch();
    return;
  }
  if (padMode) {
  if (t.isPressed()) {
    fxX = t.x; fxY = t.y;
  }
  static uint32_t lastPadUpdate = 0;
  uint32_t padNow = millis();
  uint32_t padElapsed = lastPadUpdate ? padNow - lastPadUpdate : 8;
  lastPadUpdate = padNow;

  if (t.isPressed()) {
  float speed = sqrt(
  angularVel.x * angularVel.x +
  angularVel.y * angularVel.y
);

// 連続慣性
float inertia = 0.08f + speed * 0.18f;

// 制限
if (inertia > 0.88f) inertia = 0.88f;
if (inertia < 0.05f) inertia = 0.05f;

angularVel.x *= inertia;
angularVel.y *= inertia;

    if (!touching) {
      touching = true;
      lastTouchX = t.x;
      lastTouchY = t.y;

      // Catch the coast on contact so a tap or new stroke starts still.
      angularVel = {0,0,0};
      return;
    }

    int dx = t.x - lastTouchX;
    int dy = t.y - lastTouchY;

    tapTravel += abs(dx) + abs(dy);

    lastTouchX = t.x;
    lastTouchY = t.y;

    //float speed = sqrt(dx * dx + dy * dy);

    // ======================
    // 微動ブースト（重要）
    // ======================
    float gain = 0.22f;

    if (speed < 2.0f) gain = 0.34f;
    if (speed < 1.0f) gain = 0.48f;
    if (speed < 0.5f) gain = 0.60f;

  float targetX = dy * gain;
  float targetY = -dx * gain;

// 初動はゆっくり立ち上がる
float smooth;

if (speed < 0.6f) smooth = 0.96f;
else if (speed < 1.2f) smooth = 0.78f;
else smooth = 0.42f;

if (speed < 0.65f) {

  // BALL的精密制御
  angularVel.x += dy * 0.10f;
  angularVel.y += -dx * 0.10f;

if (speed < 0.65f) {
  angularVel.x *= 0.92f;
  angularVel.y *= 0.92f;
}

fxPrevX = fxX;
fxPrevY = fxY;

fxX = t.x;
fxY = t.y;

float ddx = fxX - fxPrevX;
float ddy = fxY - fxPrevY;

fxPower = sqrt(ddx * ddx + ddy * ddy);
fxTouch = true;

} else {

  // 通常PAD
  angularVel.x = angularVel.x * 0.35f + dy * gain * 0.65f;
  angularVel.y = angularVel.y * 0.35f + -dx * gain * 0.65f;
}


} else {

    touching = false;

    fxTouch = false;
    fxPower *= 0.90f;
    // Preserve release velocity; decay by elapsed time rather than frame count.
    constexpr float PAD_COAST_MS = 160.0f;
    float decay = expf(-(float)padElapsed / PAD_COAST_MS);
    angularVel.x *= decay;
    angularVel.y *= decay;
    if (fabsf(angularVel.x) < 0.012f) angularVel.x = 0;
    if (fabsf(angularVel.y) < 0.012f) angularVel.y = 0;
  }
  return;
}
  
  // =========================
  // TRACKBALL MODE
  // =========================

  if(t.isPressed()){

    // ===== 初タッチ =====
    if (!touching) {
      touching = true;

      angularVel = {0, 0, 0};
      ballPrecisionActive = false;
      stableAxis = {0, 0, 0};
      rotAxis = {0, 0, 0};
      movementStarted = false;

      accDX = 0;
      accDY = 0;

      lastTouchX = t.x;
      lastTouchY = t.y;

      return; // 初回は差分なし
    }

    // ===== 差分取得 =====
    int rawDX = t.x - lastTouchX;
    int rawDY = t.y - lastTouchY;

    lastTouchX = t.x;
    lastTouchY = t.y;

    // =========================
    // BALL 精密操作モード
    // 慣性OFF / 軸固定なし / PAD的な直入力
    // =========================
    float rawSpeed = sqrt(rawDX * rawDX + rawDY * rawDY);

    if (rawSpeed <= 4.0f) {

      tapTravel += abs(rawDX) + abs(rawDY);
      ballPrecisionActive = true;

      // 軸固定を使わない
      stableAxis = {0, 0, 0};

      // Fine motion is linear; angular velocity only animates the sphere.
      ballFineDX = rawDX * BALL_FINE_GAIN;
      ballFineDY = rawDY * BALL_FINE_GAIN;
      angularVel.x = rawDY * 0.008f;
      angularVel.y = -rawDX * 0.008f;

      // 回転適用
      Vec3 axisX = rotate({1,0,0});
      Vec3 axisY = rotate({0,1,0});

      Vec3 worldAxis = axisX * angularVel.x + axisY * angularVel.y;

      float angle = sqrt(
        angularVel.x * angularVel.x +
        angularVel.y * angularVel.y
      );

      if (angle > 0.0001f) {
        worldAxis.normalize();

        rotAxis.x += worldAxis.x * angle;
        rotAxis.y += worldAxis.y * angle;
        rotAxis.z += worldAxis.z * angle;
      }

      return;
    }

    ballPrecisionActive = false;

    tapTravel += abs(rawDX) + abs(rawDY);
    accDX += (float)rawDX;
    accDY += (float)rawDY;

    int dx = (int)accDX;
    int dy = (int)accDY;

    accDX -= dx;
    accDY -= dy;

    float moveAmount = fabs(dx) + fabs(dy);

    // ===== 初動ロック =====
    if (!movementStarted) {
    if (moveAmount < 0.25f) {
      return;
    }

    movementStarted = true;

    // 初動ジャンプ防止を弱める
    accDX *= 0.7f;
    accDY *= 0.7f;
  }

    // ===== スピード =====
    float speed = sqrt(dx*dx + dy*dy);

    // ===== 軸生成 =====
    Vec3 inputAxis = {(float)dy, (float)-dx, 0.0f};

    float len = sqrt(inputAxis.x*inputAxis.x + inputAxis.y*inputAxis.y);
    if (len > 0.0f) {
      inputAxis.x /= len;
      inputAxis.y /= len;
    }

    // ===== 初動で軸を固定 =====
    if (stableAxis.x == 0 && stableAxis.y == 0) {
      stableAxis = inputAxis;
    }

    // ===== なめらか追従 =====
        // ===== 速度カーブ =====
    float v = speed;
    float stability;

    if (v < 1.2f) {
      stability = 0.25f;
    } else if (v < 2.0f) {
      stability = 0.65f;
    } else {
      stability = 0.92f;
    }

    stableAxis.x = stableAxis.x * stability + inputAxis.x * (1.0f - stability);
    stableAxis.y = stableAxis.y * stability + inputAxis.y * (1.0f - stability);

    float slen = sqrt(stableAxis.x*stableAxis.x + stableAxis.y*stableAxis.y);
    if (slen > 0.0f) {
      stableAxis.x /= slen;
      stableAxis.y /= slen;
    }

    Vec3 axis = stableAxis;


   // デッドゾーン圧縮
    if (v < 0.5f) {
      v = v * 0.5f;  // ← 完全ゼロにしない
    }
    

    // 低速ブースト（滑らかに）
    float lowBoost = 1.0f;
    if (v > 0 && v < 2.0f) {
      float t = v / 2.0f;          // 0〜1
      lowBoost = 1.5f - 0.5f * t;  // 1.5 → 1.0 に減衰
    }

    float microBoost = 0.0f;
    if (v < 1.0f) {
      float t = 1.0f - (v / 1.0f);  // 1→0
      microBoost = pow(t, 2.0f) * 0.05f;           // ←ここが重要
    }

    float power;

    if (v < 1.0f) {
      // ★微動ゾーン（ほぼリニア）
      power = v * sensGain * 2.8f;
    } else {
      // ★加速ゾーン
      float t = v - 1.0f;
      power = (1.0f + t * t*0.60f) * sensGain;
    }
    
    if (speed < 0.5f) {
    // 何もしない（減衰しない）
    } else if (speed < 1.5f) {
      angularVel.x *= 0.9f;
      angularVel.y *= 0.9f;
    }

    // ===== 合成 =====
    float follow;

    if (v < 1.0f) {
      follow = 0.90f;
    } else if (v < 2.0f) {
      follow = 0.70f;
    } else {
      follow = 0.45f;
    }


    angularVel.x = angularVel.x * (1.0f - follow) + axis.x * power * follow;
    angularVel.y = angularVel.y * (1.0f - follow) + axis.y * power * follow;
    float directPower = 0.0f;

      if (v < 0.8f) {
        float t = (0.8f - v) / 0.8f;
        directPower = t * 0.05f;
      }

      float finalPower = power + directPower;
    
    
    // ===== 微動補助 =====
    if (v < 1.2f) {
      float direct = (1.2f - v) / 1.2f;
      angularVel.x += axis.x * direct * 0.10f;
      angularVel.y += axis.y * direct * 0.10f;
    }
    
    
      // ===== 回転適用 =====
    Vec3 axisX = rotate({1,0,0});
    Vec3 axisY = rotate({0,1,0});

    Vec3 worldAxis = axisX * angularVel.x + axisY * angularVel.y;

    float angle = sqrt(angularVel.x*angularVel.x + angularVel.y*angularVel.y);

    if (angle > 0.0001f) {
      worldAxis.normalize();

      rotAxis.x += worldAxis.x * angle;
      rotAxis.y += worldAxis.y * angle;
      rotAxis.z += worldAxis.z * angle;
    }

  } else {

    // ===== タッチ終了 =====
    touching = false;
    stableAxis = {0,0,0};

    // 精密操作中に離した場合は慣性を残さない
    if (ballPrecisionActive) {
      angularVel = {0,0,0};
      ballPrecisionActive = false;
    }
  }

  // ===== 慣性 =====
  if(!touching){

    Vec3 axisX = rotate({1,0,0});
    Vec3 axisY = rotate({0,1,0});

    Vec3 worldAxis = axisX * angularVel.x + axisY * angularVel.y;

    float angle = sqrt(angularVel.x*angularVel.x + angularVel.y*angularVel.y);

    if (angle > 0.0001f) {
      worldAxis.normalize();

      rotAxis.x += worldAxis.x * angle;
      rotAxis.y += worldAxis.y * angle;
      rotAxis.z += worldAxis.z * angle;
    }

    float speed = sqrt(angularVel.x*angularVel.x + angularVel.y*angularVel.y);

    float f;
    if (speed > 4.0f) f = 0.75f;
    else if (speed > 1.0f) f = 0.70f;
    else f = 0.65f;

    angularVel.x *= f;
    angularVel.y *= f;

    if (fabs(angularVel.x) < 0.05f) angularVel.x = 0;
    if (fabs(angularVel.y) < 0.05f) angularVel.y = 0;
  }
}

void updateVirtualTouch() {
  auto t = pointerTouch;
  uint32_t now = millis();
  float dt = lastVirtualUpdate ? fminf(40.0f, (float)(now-lastVirtualUpdate)) : 8.0f;
  lastVirtualUpdate=now;
  virtualDX=virtualDY=0;
  angularVel={0,0,0};
  touching=t.isPressed();
  if (!touching) {
    rotorTracking=false; pointTracking=false; pointBoost=0;
    if (mode==ROTARY) { scrollRemainder=0; pendingVolumeKeys=0; rotaryUnmuteRequested=false; }
    stickX=stickY=0;
    return;
  }
  fxX=t.x; fxY=t.y;
  float x=t.x-160.0f, y=t.y-(mode==ROTARY ? 108.0f : 112.0f);
  float r=sqrtf(x*x+y*y);
  if (mode == TRACKPOINT) {
    if (!pointTracking) {
      pointOriginX=t.x; pointOriginY=t.y;
      pointHoldX=pointHoldY=0; pointHoldAt=now; pointBoost=0;
      pointTracking=true;
    }
    x=t.x-pointOriginX; y=t.y-pointOriginY;
    r=sqrtf(x*x+y*y);
    float amount=constrain((r-3.0f)/37.0f,0.0f,1.0f);
    stickX=r>0 ? x/r*amount : 0;
    stickY=r>0 ? y/r*amount : 0;
    // A neutral finger never accelerates. Reset dwell after a meaningful position change.
    float hx=x-pointHoldX, hy=y-pointHoldY;
    if (amount<=0 || hx*hx+hy*hy>9.0f) {
      pointHoldAt=now; pointHoldX=x; pointHoldY=y;
    }
    // Wide fine-control range: no dwell acceleration within 18 touch pixels.
    float dwell=constrain(((float)(now-pointHoldAt)-700.0f)/1800.0f,0.0f,1.0f);
    float boostRange=constrain((r-18.0f)/22.0f,0.0f,1.0f);
    pointBoost=dwell*boostRange*0.12f;
    if (amount>0) pointerGestureCommitted=true;
    float fine=constrain((r-3.0f)/9.0f,0.0f,1.0f);
    float travel=constrain((r-12.0f)/28.0f,0.0f,1.0f);
    float baseSpeed=0.65f*powf(fine,1.5f)+7.85f*powf(travel,2.0f);
    float speed=baseSpeed*(1.0f+pointBoost)*dt/16.0f;
    virtualDX=r>0 ? x/r*speed : 0;
    virtualDY=r>0 ? y/r*speed : 0;
  } else if (mode == ROTARY) {
    if (r<32) { rotorTracking=false; scrollRemainder=0; pendingVolumeKeys=0; rotaryUnmuteRequested=false; return; }
    float angle=atan2f(y,x);
    if (rotorTracking) {
      float delta=angle-lastRotorAngle;
      if (delta>PI) delta-=2*PI;
      if (delta<-PI) delta+=2*PI;
      // Reject impossible one-sample jumps instead of issuing a scroll burst.
      if (fabsf(delta)<PI/2) {
        // On reversal discard old-direction debt, including fractional detents.
        if (fabsf(delta)>0.004f && rotorDirection && (delta>0 ? 1 : -1)!=rotorDirection) {
          scrollRemainder=0; pendingVolumeKeys=0;
        }
        scrollRemainder += delta/(2*PI/(rotaryScrollMode ? 24.0f : 48.0f));
        rotorAngle += delta;
        rotaryTurnFromStart+=delta;
        if (fabsf(delta)>0.004f) {
          rotorDirection=delta>0 ? 1 : -1;
          rotorMotionAt=now;

        }
        // A tap wobble is not a rotation: require sustained angular and spatial motion.
        if (fabsf(rotaryTurnFromStart)>=0.16f && tapMaxDistance>5.0f) {
          pointerGestureCommitted=true;
          if (knobMuted && !rotaryScrollMode) rotaryUnmuteRequested=true;
        }
      }
    }
    lastRotorAngle=angle; rotorTracking=true;
  } else {
    float amount=constrain((r-10.0f)/58.0f,0.0f,1.0f);
    stickX=r>0 ? x/r*amount : 0;
    stickY=r>0 ? y/r*amount : 0;
    if (amount>0) pointerGestureCommitted=true;
    float speed=16.0f*powf(amount,1.8f)*dt/16.0f;
    virtualDX=r>0 ? x/r*speed : 0;
    virtualDY=r>0 ? y/r*speed : 0;
  }
}

void drawVirtualController() {
  if (!padCanvasReady) return;
  const bool scrollVisual=isScrollMode();
  padCanvas.fillSprite(scrollVisual ? padCanvas.color565(12,5,24) : padCanvas.color565(2,9,16));
  const int cx=160, cy=94;
  auto faint=scrollVisual ? padCanvas.color565(48,22,75) : padCanvas.color565(10,38,48);
  auto bright=scrollVisual ? padCanvas.color565(185,115,255) : padCanvas.color565(55,215,195);
  if (mode == TRACKPOINT) {
    // The cap stays anchored visually; finger displacement is relative to touch-down.
    auto glow=scrollVisual ? padCanvas.color565(185,115,255) : padCanvas.color565(250,65,65);
    auto rim=scrollVisual ? padCanvas.color565(75,32,110) : padCanvas.color565(90,20,25);
    padCanvas.drawCircle(cx,cy,62,faint);
    padCanvas.drawLine(cx-72,cy,cx+72,cy,faint);
    padCanvas.drawLine(cx,cy-72,cx,cy+72,faint);
    padCanvas.fillEllipse(cx,cy+9,37,29,padCanvas.color565(1,3,7));
    int px=cx+stickX*12, py=cy+stickY*12;
    padCanvas.fillCircle(px,py,32,rim);
    padCanvas.fillCircle(px-1,py-2,28,scrollVisual ? padCanvas.color565(123,48,182) : padCanvas.color565(175,25,35));
    padCanvas.fillCircle(px-3,py-5,23,scrollVisual ? padCanvas.color565(162,72,220) : padCanvas.color565(224,43,50));
    for (int y=-15;y<=15;y+=6) for (int x=-15;x<=15;x+=6) {
      if (x*x+y*y<320) padCanvas.fillCircle(px+x,py+y,1,rim);
    }
    padCanvas.drawCircle(px,py,31,glow);
    for (int i=0;i<(int)(48*pointBoost/0.12f);++i) {
      float a=-PI/2+i*2*PI/48, b=a+2*PI/48;
      padCanvas.drawLine(cx+cosf(a)*41,cy+sinf(a)*41,cx+cosf(b)*41,cy+sinf(b)*41,glow);
    }
    padCanvas.fillCircle(px-12,py-14,3,padCanvas.color565(255,175,170));
    padCanvas.setTextColor(glow); padCanvas.setTextSize(1);
    padCanvas.setCursor(73,162); padCanvas.print("SHIFT + HOLD: SPEED");
    padCanvas.setCursor(61,178); padCanvas.print("RETURN / RELEASE: STOP");
  } else if (mode == ROTARY) {
    const int ky=90;
    uint32_t now=millis();
    static uint32_t lastKnobFrame=0;
    static float displayAngle=-PI/2;
    static float colorR=55, colorG=215, colorB=195;
    uint32_t elapsed=lastKnobFrame ? now-lastKnobFrame : 32;
    if (elapsed>150) displayAngle=rotorAngle;
    float blend=1.0f-expf(-fminf((float)elapsed,100.0f)/45.0f);
    displayAngle+=(rotorAngle-displayAngle)*blend;
    lastKnobFrame=now;
    float activity=rotorMotionAt ? expf(-(float)(now-rotorMotionAt)/300.0f) : 0;
    float rr=rotorDirection<0 ? 165 : 45;
    float gg=rotorDirection<0 ? 110 : 240;
    float bb=rotorDirection<0 ? 245 : 195;
    float targetR=55+(rr-55)*activity;
    float targetG=180+(gg-180)*activity;
    float targetB=180+(bb-180)*activity;
    if (scrollVisual) {
      targetR=175+45*activity; targetG=90+45*activity; targetB=245;
    }
    if (knobMuted && !rotaryScrollMode) {
      targetR=235; targetG=190; targetB=95;
    }
    colorR+=(targetR-colorR)*blend;
    colorG+=(targetG-colorG)*blend;
    colorB+=(targetB-colorB)*blend;
    bright=padCanvas.color565(colorR,colorG,colorB);
    // A faint outer bloom is always present; rotation gently lifts its brightness.
    for (int r=89;r>=85;--r) {
      float light=(90-r)/5.0f*(0.10f+0.18f*activity);
      padCanvas.drawCircle(cx,ky,r,padCanvas.color565(colorR*light,colorG*light,colorB*light));
    }
    padCanvas.fillEllipse(cx,ky+6,86,79,padCanvas.color565(1,3,7));
    padCanvas.fillCircle(cx,ky,84,(knobMuted && !rotaryScrollMode) ? padCanvas.color565(47,36,14) : (scrollVisual ? padCanvas.color565(40,20,64) : padCanvas.color565(14,44,49)));
    padCanvas.drawCircle(cx,ky,84,padCanvas.color565(colorR*0.7f,colorG*0.7f,colorB*0.7f));
    for (int i=0;i<48;++i) {
      float a=i*2*PI/48+displayAngle;
      padCanvas.drawLine(cx+cosf(a)*77,ky+sinf(a)*77,
                         cx+cosf(a)*82,ky+sinf(a)*82,padCanvas.color565(3,18,23));
    }
    padCanvas.fillCircle(cx,ky,74,(knobMuted && !rotaryScrollMode) ? padCanvas.color565(30,23,10) : (scrollVisual ? padCanvas.color565(22,12,40) : padCanvas.color565(5,26,35)));
    padCanvas.fillCircle(cx-2,ky-3,70,(knobMuted && !rotaryScrollMode) ? padCanvas.color565(63,48,20) : (scrollVisual ? padCanvas.color565(55,27,83) : padCanvas.color565(13,52,61)));
    padCanvas.drawCircle(cx,ky,74,bright);
    padCanvas.fillCircle(cx,ky,53,(knobMuted && !rotaryScrollMode) ? padCanvas.color565(38,29,12) : (scrollVisual ? padCanvas.color565(29,15,51) : padCanvas.color565(7,31,42)));
    padCanvas.drawCircle(cx,ky,53,faint);
    // Wide illuminated position marker follows accumulated rotation.
    int px=cx+cosf(displayAngle)*65, py=ky+sinf(displayAngle)*65;
    padCanvas.drawLine(cx+cosf(displayAngle)*52,ky+sinf(displayAngle)*52,px,py,bright);
    padCanvas.fillCircle(px,py,5,bright);
    const char *label=rotaryScrollMode ? "SCROLL" : knobMuted ? "MUTE" : "VOL";
    if (!rotaryScrollMode && !knobMuted && millis()-lastMediaAt<650 && lastMediaAt && lastMediaKey!=1) {
      label=lastMediaKey==2 ? "VOL+" : "VOL-";
    }
    padCanvas.setTextColor(bright); padCanvas.setTextSize(2);
    padCanvas.setCursor(cx-(strlen(label)*12)/2,ky-7); padCanvas.print(label);
    padCanvas.setTextSize(1); padCanvas.setCursor(64,178);
    padCanvas.print(rotaryScrollMode ? "CW: DOWN  CCW: UP  TAP: CLICK" : "CW: VOL+  CCW: VOL-  TAP: MUTE");
  } else {
    // Recessed socket and low housing keep the original luminous colour scheme.
    padCanvas.fillEllipse(cx,cy+7,71,60,padCanvas.color565(1,4,8));
    padCanvas.fillCircle(cx,cy,68,(scrollVisual ? padCanvas.color565(24,12,39) : padCanvas.color565(6,24,31)));
    padCanvas.drawCircle(cx,cy,68,(scrollVisual ? padCanvas.color565(69,32,100) : padCanvas.color565(15,58,65)));
    padCanvas.drawCircle(cx,cy,65,faint);
    padCanvas.fillCircle(cx,cy,55,padCanvas.color565(2,12,20));
    padCanvas.drawCircle(cx,cy,55,padCanvas.color565(7,32,43));
    padCanvas.drawLine(cx-52,cy,cx+52,cy,faint);
    padCanvas.drawLine(cx,cy-52,cx,cy+52,faint);
    for (int i=0;i<4;++i) {
      float a=i*PI/2;
      padCanvas.drawLine(cx+cosf(a)*60,cy+sinf(a)*60,
                         cx+cosf(a)*64,cy+sinf(a)*64,bright);
    }
    padCanvas.fillCircle(cx,cy,12,padCanvas.color565(1,5,10));
    padCanvas.drawCircle(cx,cy,12,padCanvas.color565(13,50,57));
    int px=cx+stickX*55, py=cy+stickY*55;
    // A soft shadow and a shaded shaft make the handle read as a physical stick.
    padCanvas.fillEllipse(px+6,py+10,24,11,padCanvas.color565(1,5,9));
    float shaftLen=sqrtf((float)((px-cx)*(px-cx)+(py-cy)*(py-cy)));
    float nx=shaftLen>0 ? -(py-cy)/shaftLen*4 : 4;
    float ny=shaftLen>0 ? (px-cx)/shaftLen*4 : 0;
    auto shaft=(scrollVisual ? padCanvas.color565(94,48,130) : padCanvas.color565(30,86,95));
    padCanvas.fillTriangle(cx+nx,cy+ny,cx-nx,cy-ny,px+nx,py+ny,shaft);
    padCanvas.fillTriangle(cx-nx,cy-ny,px-nx,py-ny,px+nx,py+ny,shaft);
    padCanvas.drawLine(cx-1,cy-2,px-1,py-2,(scrollVisual ? padCanvas.color565(170,115,209) : padCanvas.color565(77,153,155)));
    // Cap: dark underside, luminous rim, concave grip, upper-left highlight.
    padCanvas.fillCircle(px,py+4,23,padCanvas.color565(3,22,28));
    padCanvas.fillCircle(px,py,23,(scrollVisual ? padCanvas.color565(143,72,211) : padCanvas.color565(30,138,136)));
    padCanvas.fillCircle(px-1,py-2,21,(scrollVisual ? padCanvas.color565(70,34,116) : padCanvas.color565(12,76,87)));
    padCanvas.fillCircle(px-2,py-3,18,(scrollVisual ? padCanvas.color565(94,44,153) : padCanvas.color565(15,96,104)));
    padCanvas.fillCircle(px,py,12,(scrollVisual ? padCanvas.color565(43,20,76) : padCanvas.color565(7,49,63)));
    padCanvas.drawCircle(px,py,12,(scrollVisual ? padCanvas.color565(117,57,177) : padCanvas.color565(26,115,121)));
    padCanvas.drawCircle(px,py,22,bright);
    padCanvas.fillCircle(px-9,py-10,3,(scrollVisual ? padCanvas.color565(218,184,255) : padCanvas.color565(113,214,204)));
    padCanvas.setTextColor(bright); padCanvas.setTextSize(1);
    padCanvas.setCursor(71,178); padCanvas.print(scrollVisual ? "TILT: SCROLL  RELEASE: STOP" : "TILT: MOVE   RELEASE: STOP");
  }
  padCanvas.pushSprite(0,18);
}

void drawCore() {

  if (clickFx <= 0.01f) return;

  static float phase = 0.0f;
  phase += 0.12f;

  // =====================
  // 3D中心
  // =====================
  Vec3 corePos = {0,0,0};
  Vec3 v = rotate(corePos);

  v.z += CAMERA_Z;
  if (v.z <= 0) return;

  float s = FOV / v.z;

  int cx = v.x * s + CANVAS_WIDTH  / 2;
  int cy = v.y * s + CANVAS_HEIGHT / 2;

  // 揺らぎ
  cx += sin(phase * 0.9f) * 2.5f * clickFx;
  cy += cos(phase * 1.2f) * 2.5f * clickFx;

  // =====================
  // 球色に合わせた抽象光
  // =====================
  for (int i = 5; i >= 0; i--) {

    int rr = 7 + i * 4 + clickFx * 6;

    float fade = (float)i / 5.0f;

    uint8_t r = 0;
    uint8_t g = 40 + clickFx * 90 * fade;
    uint8_t b = 18 + clickFx * 45 * fade;

    uint16_t col = isScrollMode() ? canvas.color565(40+clickFx*110*fade, 15+clickFx*45*fade, 70+clickFx*150*fade) : canvas.color565(r, g, b);

    canvas.fillCircle(cx, cy, rr, col);
  }

  // 中心気配だけ
  canvas.fillCircle(
    cx,
    cy,
    2 + clickFx,
    isScrollMode() ? canvas.color565(190, 120, 255) : canvas.color565(20, 180, 60)
  );
}

void drawSphere(){

  canvas.fillSprite(TFT_BLACK);

  std::vector<Vec2> proj(vertices.size());
  std::vector<Vec3> rotv(vertices.size());

  // 頂点変換
  for(size_t i=0;i<vertices.size();i++){
    Vec3 v = rotate(vertices[i]);
    v.z += CAMERA_Z;

    if(v.z<=0){
      proj[i]={-9999,-9999};
      continue;
    }

    float s = FOV/v.z;

    proj[i].x = v.x*s + CANVAS_WIDTH/2;
    proj[i].y = v.y*s + CANVAS_HEIGHT/2;

    rotv[i]=v;
  }

  // Zソート
  std::vector<std::pair<float,int>> zsort;
  for(size_t i=0;i<quads.size();i++){
    Vec3 c = rotate(quads[i].center);
    zsort.push_back({c.z, i});
  }
std::sort(zsort.begin(), zsort.end(),
          [](const std::pair<float,int>& a,
             const std::pair<float,int>& b) {
            return a.first > b.first;
          });

  // 描画
  for(auto &p:zsort){
    Quad &q = quads[p.second];

    // ★透明は描かない
    //if(q.team==0) continue;

    Vec2 pt[4];
    Vec3 rv[4];

    for(int i=0;i<4;i++){
      pt[i]=proj[q.v[i]];
      rv[i]=rotv[q.v[i]];
    }

    if(pt[0].x==-9999) continue;

    Vec3 e1 = rv[1]-rv[0];
    Vec3 e2 = rv[2]-rv[0];
    Vec3 n  = cross(e1,e2);

    // 裏面


float shade = (rv[0].z - CAMERA_Z)/SPHERE_RADIUS;
shade = constrain(shade,0,1);

float glow = pow(shade, 2.0f);
float rim  = pow(1.0f - fabs(n.z), 3.0f);

uint8_t g = 120 + glow * 135 + rim * 120;
uint8_t b = glow * 80;

uint16_t col = canvas.color565(0, g, b);


// ===== 非対称マーカー追加 =====

// 極（上下）
float pole = vertices[q.v[0]].y / SPHERE_RADIUS;

if (pole > 0.6f) {
  float t = (pole - 0.6f) / 0.4f;

  uint8_t g = 180 + t * 75;
  uint8_t r = t * 40;
  uint8_t b = t * 10;

  float speed = sqrt(angularVel.x*angularVel.x + angularVel.y*angularVel.y);

  if (speed > 0.2f && random(0,100) < 30) {
    g = constrain(g + 100, 0, 255); // メイン発光
    r = constrain(r + 20, 0, 255);  // 少しだけ暖色
    // bは上げない → 緑維持
  }

  col = canvas.color565(r, g, b);
}

if (pole < -0.6f) {
  float t = (-pole - 0.6f) / 0.4f;

  uint8_t g = 180 + t * 75;
  uint8_t r = 0;
  uint8_t b = t * 30;  // ←青をかなり抑える

  float speed = sqrt(angularVel.x*angularVel.x + angularVel.y*angularVel.y);

  if (speed > 0.2f && random(0,100) < 30) {
    g = constrain(g + 100, 0, 255);
    // bはほぼ上げない
  }

  col = canvas.color565(r, g, b);
}

// ===== ベース座標（球に貼り付く） =====
if (isScrollMode()) {
  float highlight=fminf(1.0f, glow+rim*0.35f);
  float poleLight=fmaxf(0.0f, (fabsf(pole)-0.6f)/0.4f);
  col=canvas.color565(95+highlight*70+poleLight*45, 35+highlight*45+poleLight*40, 175+highlight*45+poleLight*35);
}
Vec3 base = vertices[q.v[0]];
    canvas.fillTriangle(pt[0].x,pt[0].y,pt[1].x,pt[1].y,pt[2].x,pt[2].y,col);
    canvas.fillTriangle(pt[0].x,pt[0].y,pt[2].x,pt[2].y,pt[3].x,pt[3].y,col);

    canvas.drawLine(pt[0].x,pt[0].y,pt[1].x,pt[1].y, TFT_BLACK);
    canvas.drawLine(pt[1].x,pt[1].y,pt[2].x,pt[2].y, TFT_BLACK);
    canvas.drawLine(pt[2].x,pt[2].y,pt[3].x,pt[3].y, TFT_BLACK);
    canvas.drawLine(pt[3].x,pt[3].y,pt[0].x,pt[0].y, TFT_BLACK);

  }


// // =====================
// // CLICK RIPPLE (BALL thin)
// // =====================
// if (clickFx > 0.01f) {

//   int cx = CANVAS_WIDTH / 2;
//   int cy = CANVAS_HEIGHT / 2;

//   int rr = SPHERE_RADIUS + (1.0f - clickFx) * 38;

//   uint16_t col = canvas.color565(
//     90 + clickFx * 50,
//     180 + clickFx * 50,
//     180 + clickFx * 40
//   );

//   // 1本線のみ（細く）
//   canvas.drawCircle(cx, cy, rr, col);
// }


// =====================
// CLICK CORE ONLY
// =====================
if (clickFx > 0.01f) {
  drawCore();
}


  canvas.pushSprite(
    (M5.Display.width()-CANVAS_WIDTH)/2,
    (M5.Display.height()-CANVAS_HEIGHT)/2
  );
}


void drawKaossPadFX() {

  // 背景
  M5.Display.fillScreen(TFT_BLACK);

  // グリッド
  for (int x = 0; x < 320; x += 40)
    M5.Display.drawFastVLine(x, 0, 240, TFT_DARKGREY);

  for (int y = 0; y < 240; y += 40)
    M5.Display.drawFastHLine(0, y, 320, TFT_DARKGREY);

  // 色変化
  uint16_t col = TFT_CYAN;

  if (fxPower > 2.0f) col = TFT_GREEN;
  if (fxPower > 4.0f) col = TFT_YELLOW;
  if (fxPower > 7.0f) col = TFT_RED;

  // 軌跡
  M5.Display.drawLine(
    (int)fxPrevX,
    (int)fxPrevY,
    (int)fxX,
    (int)fxY,
    col
  );

  // リング
  int r = 12 + fxPower * 2.0f;

  M5.Display.drawCircle((int)fxX, (int)fxY, r, col);
  M5.Display.drawCircle((int)fxX, (int)fxY, r + 1, col);

  // 中心点
  M5.Display.fillCircle((int)fxX, (int)fxY, 3, TFT_WHITE);
  
  // =====================
// CLICK RIPPLE
// =====================
if (clickFx > 0.01f) {

  int r = 20 + (1.0f - clickFx) * 80;

  uint16_t col = M5.Display.color565(
    255,
    255 * clickFx,
    255 * clickFx
  );

  M5.Display.drawCircle((int)trailX, (int)trailY, r, col);
  M5.Display.drawCircle((int)trailX, (int)trailY, r + 2, col);
}



  M5.Display.setCursor(10,10);
  M5.Display.setTextSize(2);
  M5.Display.setTextColor(TFT_WHITE);
  M5.Display.println("TRACKPAD MODE");
}

void drawCursorTrailFX() {
  if (!padCanvasReady) return;
  const bool scrollVisual=isScrollMode();
  uint32_t now = millis();
  const int w = 320, h = 190;
  // Quiet background with widely spaced guides: the whole pad is the canvas.
  for (int y = 0; y < h; y += 10) {
    padCanvas.fillRect(0, y, w, 10, (scrollVisual ? padCanvas.color565(12 + y/24, 4 + y/40, 23 + y/16) : padCanvas.color565(2, 7 + y/35, 13 + y/24)));
  }
  for (int x = 0; x < w; x += 80) {
    padCanvas.drawFastVLine(x, 0, h, (scrollVisual ? padCanvas.color565(31, 13, 47) : padCanvas.color565(5, 19, 27)));
  }
  for (int y = 35; y < h; y += 60) {
    padCanvas.drawFastHLine(0, y, w, (scrollVisual ? padCanvas.color565(31, 13, 47) : padCanvas.color565(5, 19, 27)));
  }

  struct Trace { float x=0,y=0; uint32_t time=0; bool active=false; };
  static Trace trace[24];
  static uint8_t head = 0;
  if (pointerTouch.isPressed()) {
    trace[head].x=fxX; trace[head].y=fxY-18;
    trace[head].time=now; trace[head].active=true;
    head = (head + 1) % 24;
  }
  // Oldest to newest, fading in place instead of pulling back to a centre.
  for (int k=0; k<24; ++k) {
    int idx = (head + k) % 24;
    auto &pt = trace[idx];
    uint32_t age = now - pt.time;
    if (!pt.active || age >= 650) continue;
    float alpha = 1.0f - age/650.0f;
    auto color = (scrollVisual ? padCanvas.color565(145*alpha, 65*alpha, 225*alpha) : padCanvas.color565(8*alpha, 110*alpha, 140*alpha));
    if (k>0) {
      auto &prev = trace[(idx+23)%24];
      if (prev.active && now-prev.time < 650 && pt.time-prev.time < 100) {
        padCanvas.drawLine(prev.x, prev.y, pt.x, pt.y, color);
      }
    }
    padCanvas.fillCircle(pt.x, pt.y, 1 + 3*alpha, color);
  }
  // Touch halo stays exactly under the finger; soft layers replace a hard tether.
  if (pointerTouch.isPressed()) {
    int x = fxX, y = fxY - 18;
    for (int r=22; r>=4; r-=3) {
      float light = (23-r)/19.0f;
      padCanvas.fillCircle(x, y, r, (scrollVisual ? padCanvas.color565(22 + 85*light, 10 + 40*light, 42 + 150*light) : padCanvas.color565(4 + 12*light, 25 + 95*light, 40 + 115*light)));
    }
    padCanvas.fillCircle(x, y, 2, (scrollVisual ? padCanvas.color565(231, 205, 255) : padCanvas.color565(190, 245, 240)));
  }
  // Independent rings let rapid clicks overlap naturally at their own origins.
  for (auto &wave : padRipples) {
    if (!wave.active) continue;
    float t = (now - wave.start) / 850.0f;
    if (t >= 1) { wave.active=false; continue; }
    float ease = 1.0f - (1.0f-t)*(1.0f-t);
    float fade = (1.0f-t)*(1.0f-t);
    int radius = 4 + 110*ease;
    auto col = (scrollVisual ? padCanvas.color565(190*fade, 115*fade, 255*fade) : padCanvas.color565(90*fade, 220*fade, 210*fade));
    padCanvas.drawCircle(wave.x, wave.y, radius, col);
    padCanvas.drawCircle(wave.x, wave.y, radius+1, col);
    if (t>0.10f) {
      padCanvas.drawCircle(wave.x, wave.y, 3 + 76*ease,
        (scrollVisual ? padCanvas.color565(100*fade, 45*fade, 155*fade) : padCanvas.color565(35*fade, 95*fade, 115*fade)));
    }
  }
  padCanvas.pushSprite(0,18);
}


// Send standard relative HID reports; discard motion while disconnected.
void sendMouseDelta() {
  static float accumX = 0, accumY = 0;
  static bool previousTouch = false;
  static Mode lastSendMode=BALL;
  static bool lastScrollMode=false;
  static float pointerWheelRemainder=0, pointerHWheelRemainder=0;
  bool scrollMode=isScrollMode();
  if (lastSendMode!=mode || lastScrollMode!=scrollMode) {
    accumX=accumY=pointerWheelRemainder=pointerHWheelRemainder=0;
    lastSendMode=mode; lastScrollMode=scrollMode;
  }
  if (touching != previousTouch) accumX = accumY = 0;
  previousTouch = touching;
  if (!bleMouse.isConnected()) {
    accumX = accumY = 0;
    scrollRemainder=0; pointerWheelRemainder=pointerHWheelRemainder=0;
    return;
  }
  if (mode==ROTARY && tapArmed && !pointerGestureCommitted) return;
  // Small taps must not move the cursor before their click.
  if (tapArmed && !pointerGestureCommitted && !keyA) {
    accumX = accumY = 0;
    return;
  }
  int wheel=0, hWheel=0;
  if (mode == ROTARY) {
    wheel=constrain((int)scrollRemainder,-8,8);
    scrollRemainder-=rotaryScrollMode ? wheel : (int)scrollRemainder;
    if (rotaryScrollMode) wheel=-wheel; // clockwise = downward scroll
    else {
      if (wheel) {
        if ((wheel>0 && pendingVolumeKeys<0) || (wheel<0 && pendingVolumeKeys>0)) pendingVolumeKeys=0;
        volumeInputAt=millis();
        pendingVolumeKeys=constrain(pendingVolumeKeys+wheel,-VOLUME_QUEUE_LIMIT,VOLUME_QUEUE_LIMIT);
        if (millis()-hapticLastAt>=100) pulseHaptic(135,30);
      }
      wheel=0;
    }
  } else if (mode == JOYSTICK || mode == TRACKPOINT) {
    accumX+=virtualDX; accumY+=virtualDY;
  } else if (!padMode && ballPrecisionActive) {
    accumX += ballFineDX;
    accumY += ballFineDY;
  } else {
    float speed = sqrt(angularVel.x * angularVel.x + angularVel.y * angularVel.y);
    float scale = fmaxf(4.2f, 14.0f / (1.0f + speed * 0.75f));
    accumX += -angularVel.y * scale * 1.6f;
    accumY +=  angularVel.x * scale * 1.6f;
  }
  if (scrollMode && mode!=ROTARY) {
    // Independent fractional steps preserve fine vertical and horizontal scrolling.
    pointerWheelRemainder+=accumY/18.0f;
    pointerHWheelRemainder+=accumX/18.0f;
    accumX=accumY=0;
    int steps=constrain((int)pointerWheelRemainder,-8,8);
    pointerWheelRemainder-=steps;
    wheel=-steps; // screen-down input scrolls down
    hWheel=constrain((int)pointerHWheelRemainder,-8,8);
    pointerHWheelRemainder-=hWheel; // screen-right input pans right
  }
  // Clamp before casting to signed bytes, keeping the remainder for next frame.
  int dx = constrain((int)accumX, -127, 127);
  int dy = constrain((int)accumY, -127, 127);
  accumX -= dx;
  accumY -= dy;
  motionHaptic(dx,dy,wheel,hWheel);
  if (dx || dy || wheel || hWheel) {
    bleMouse.move(dx, dy, wheel, hWheel);
    if (wheel || hWheel) scrollSentCount+=abs(wheel)+abs(hWheel);
    if (!padMode && touching) ballPointerMoved = true;
    trailVX = dx;
    trailVY = dy;
    trailX = constrain(trailX + dx * 6.0f, 20.0f, 300.0f);
    trailY = constrain(trailY + dy * 6.0f, 20.0f, 220.0f);
  }
}

void drawStatus() {
  const bool scrollVisual=isScrollMode();
  const uint16_t statusBg=scrollVisual ? M5.Display.color565(70,27,112) : TFT_BLACK;
  const uint16_t controlsBg=scrollVisual ? M5.Display.color565(30,12,49) : TFT_BLACK;
  M5.Display.fillRect(0, 0, 320, 18, statusBg);
  M5.Display.setTextSize(1);
  M5.Display.setTextColor(scrollVisual ? TFT_WHITE : (bleMouse.isConnected() ? TFT_GREEN : TFT_YELLOW), statusBg);
  M5.Display.setCursor(4, 4);
  if (scrollVisual) M5.Display.printf("SCROLL | %s | %s  %lu", modeNames[mode], bleMouse.isConnected() ? "BLE" : "PAIR", (unsigned long)scrollSentCount);
  else if (mode==ROTARY) M5.Display.printf("%s ROTARY SEND:%lu UP:%lu", bleMouse.isConnected() ? "BLE" : "PAIR", (unsigned long)mediaSendCount, (unsigned long)mediaReleaseCount);
  else M5.Display.printf("%s %s T%lu I%lu R%lu D%lu U%lu", bleMouse.isConnected() ? "BLE" : "PAIR", modeNames[mode], (unsigned long)touchCount, (unsigned long)inputCount, (unsigned long)rejectedCount, (unsigned long)downCount, (unsigned long)upCount);
  M5.Display.fillRect(0, 208, 320, 32, controlsBg);
  if (scrollVisual) M5.Display.drawFastHLine(0,208,320,M5.Display.color565(185,115,255));
  M5.Display.setTextColor(TFT_WHITE, controlsBg);
  M5.Display.setCursor(12, 220);
  M5.Display.print(mode==ROTARY ? (rotaryScrollMode ? "A: LEFT/DRAG  B: VOL    C: MODE" : "A: MUTE     B: SCROLL   C: MODE") : (scrollVisual ? "A: LEFT B: MOVE/HOLD RIGHT C: MODE" : "A: LEFT B: SCROLL/HOLD RIGHT C: MODE"));
}
// =============================
// SETUP
// =============================
void setup(){
  auto cfg=M5.config();
  M5.begin(cfg);
  M5.Touch.end(); // custom touch sampling owns press/release IDs
  M5.BtnA.setDebounceThresh(5);
  M5.BtnB.setDebounceThresh(5);
  M5.BtnC.setDebounceThresh(5);
  M5.Power.setVibration(0);
  bleMouse.begin();
  canvas.createSprite(CANVAS_WIDTH,CANVAS_HEIGHT);
  padCanvas.setColorDepth(16);
  padCanvasReady = padCanvas.createSprite(320,190) != nullptr;
  M5.Display.setBrightness(180);

  Serial.begin(115200); 

  createQuadSphere();
}

// =============================
// LOOP
// =============================
void loop(){
  M5.update();
  updateHaptic();
  collectTouches();
  if (keyBPressed) {
    // Latch through touch release: changing modes cannot re-arm a held finger.
    suppressSwitchClicks=true; tapClickAllowed=false;
    pendingTapClicks=0; pendingMuteKeys=0;
  }
  if (mode==ROTARY && keyBPressed) {
    rotaryScrollMode=!rotaryScrollMode;
    pulseHaptic(150,40,true);
    scrollRemainder=0; pendingVolumeKeys=0; pendingMuteKeys=0;
    rotaryUnmuteRequested=false; rotorTracking=false; rotaryTurnFromStart=0;
    rightPulseUntil=0;
  }

  static bool wasConnected = false;
  static bool restartAdvertising = false;
  static uint32_t disconnectedAt = 0;
  bool connected = bleMouse.isConnected();
  if (connected != wasConnected) {
    stopHaptic();
    angularVel = {0,0,0};
    touching = false;
    tapArmed = false;
    virtualDX=virtualDY=scrollRemainder=0; rotorTracking=false;
    pendingTapClicks = 0;
    pendingMuteKeys=0; pendingVolumeKeys=0; mediaPhase=MediaPhase::Idle;
    rotaryUnmuteRequested=false; knobMuted=false;
    if (connected) bleMouse.mediaKey(0);
    rightPulseUntil = 0;
    clickPhase = ClickPhase::Idle;
    leftReported = false;
    if (connected) bleMouse.release(MOUSE_LEFT | MOUSE_RIGHT | MOUSE_MIDDLE);
    if (!connected) {
      restartAdvertising = true;
      disconnectedAt = millis();
    }
    wasConnected = connected;
  }
  updateScrollButton();
  if (restartAdvertising && millis() - disconnectedAt >= 250) {
    if (!connected) BLEDevice::startAdvertising();
    restartAdvertising = false;
  }
  if (keyCPressed) {

  if (connected) bleMouse.mediaKey(0);
  pendingVolumeKeys=0; pendingMuteKeys=0; mediaPhase=MediaPhase::Idle;
  rotaryUnmuteRequested=false;
  mode=static_cast<Mode>((mode+1)%MODE_COUNT);
  pulseHaptic(150,40,true);
  padMode=mode==PAD;
  virtualDX=virtualDY=scrollRemainder=stickX=stickY=0;
  rotorTracking=false; pointTracking=false; pointBoost=0; lastVirtualUpdate=0;

  touching = false;
  movementStarted = false;

  angularVel = {0,0,0};
  rotAxis    = {0,0,0};
  stableAxis = {0,0,0};

  trailX  = 160;
  trailY  = 120;
  trailVX = 0;
  trailVY = 0;

  fxX = 160;
  fxY = 120;
  fxPrevX = 160;
  fxPrevY = 120;

  fxPower = 0;
  fxTouch = false;

  clickFx = 0;
  tapArmed = false;

  // ★ここ重要
  M5.Display.startWrite();
  M5.Display.fillScreen(TFT_BLACK);
  M5.Display.endWrite();

  canvas.fillSprite(TFT_BLACK);
  canvas.pushSprite(0,0);


}

updateTouch();
  if (connected) updateClickReports();

  // Input and HID run between visual frames; render at most 25 times/second.
  sendMouseDelta();
  if (connected) updateMediaReports();
  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= (mode==ROTARY ? 32u : 40u)) {
    lastDraw = millis();
    clickFx *= 0.7f;
    if (clickFx < 0.01f) clickFx = 0;
    if (mode==BALL) drawSphere();
    else if (mode==PAD) drawCursorTrailFX();
    else drawVirtualController();
    drawStatus();
  }
  if (suppressSwitchClicks && !keyB && !keyA && !pointerTouch.isPressed()) suppressSwitchClicks=false;
  delay(8);
}