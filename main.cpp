/*
 * NEED FOR SPEED: UNDERGROUND PS2 EDITION (v6.0 - SCULPTED 3D & PLAYABLE BUILD)
 * Built in C++ for PlayStation 2 (PS2SDK + gsKit + libpad + DualShock 2)
 */

#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <iopcontrol.h>
#include <iopheap.h>
#include <sbv_patches.h>
#include <libpad.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define SCREEN_W 640
#define SCREEN_H 448
#define NEAR_PLANE 2.0f
#define FAR_PLANE 190.0f
#define MAX_TRAFFIC 8
#define MAX_LINES 14

static char padBuf[256] __attribute__((aligned(64)));
static char actAlign[6];
static int actuators = 0;

enum GameState {
    STATE_TITLE = 0,
    STATE_COUNTDOWN = 1,
    STATE_RACING = 2,
    STATE_GAMEOVER = 3
};

struct Vec3 {
    float x, y, z;
};

struct ScreenPt {
    float x, y, z;
    bool visible;
};

struct TrafficCar {
    float x;
    float targetX;
    float z;
    float speed;
    int colorType;
    bool overtaken;
    bool active;
};

struct SpeedLine {
    float x, y, len, speed;
};

struct RaceWorld {
    GameState gameState;
    float stateTimer;
    int frameCounter;

    float playerX;
    float playerVelX;
    float steerSmooth;
    float speed;
    float trackScroll;
    float trackDistance;
    float nitroEnergy;
    float shieldHP;

    int score;
    int bestScore;
    int comboCount;
    int comboTimer;
    int popupTimer;
    char popupText[36];
    int crashFlash;
    float camShake;

    float roadCurve;
    float roadHill;

    TrafficCar traffic[MAX_TRAFFIC];
    SpeedLine speedLines[MAX_LINES];
};

/*
 * PS2 GS RGBAQ:
 * Alpha is clamped to [0x00, 0x80] (1.0 in GS fixed point) so colors stay
 * crisp, rich, and unwashed on PlayStation 2 hardware.
 */
static inline u64 MakeColor(u8 r, u8 g, u8 b, u8 a = 0x80) {
    u8 alpha = (a > 0x80) ? 0x80 : a;
    return GS_SETREG_RGBAQ(r, g, b, alpha, 0x00);
}

static inline float ClampF(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline float GetCurveOffset(float z, float roadCurve) {
    float t = z / 150.0f;
    return roadCurve * (t * t) * 6.5f;
}

static inline float GetHillOffset(float z, float roadHill) {
    float t = z / 150.0f;
    return roadHill * (t * t) * 2.8f;
}

static void TriggerPopup(RaceWorld* w, const char* msg) {
    strncpy(w->popupText, msg, sizeof(w->popupText) - 1);
    w->popupText[sizeof(w->popupText) - 1] = 0;
    w->popupTimer = 90;
}

static void ResetRace(RaceWorld* w) {
    w->playerX = 0.0f;
    w->playerVelX = 0.0f;
    w->steerSmooth = 0.0f;
    w->speed = 0.0f;
    w->trackScroll = 0.0f;
    w->trackDistance = 0.0f;
    w->nitroEnergy = 100.0f;
    w->shieldHP = 100.0f;
    w->score = 0;
    w->comboCount = 0;
    w->comboTimer = 0;
    w->popupTimer = 0;
    w->popupText[0] = 0;
    w->crashFlash = 0;
    w->camShake = 0.0f;

    for (int i = 0; i < MAX_TRAFFIC; i++) {
        int lane = (i % 3) - 1;
        w->traffic[i].x = lane * 3.4f;
        w->traffic[i].targetX = w->traffic[i].x;
        w->traffic[i].z = 56.0f + i * 21.0f;
        w->traffic[i].speed = 34.0f + (i % 4) * 6.0f;
        w->traffic[i].colorType = 1 + (i % 3);
        w->traffic[i].overtaken = false;
        w->traffic[i].active = true;
    }
}

static ScreenPt Project3D(const Vec3& p, float camX, float camY, float camZ, float fovScale) {
    ScreenPt out;
    float rx = p.x - camX;
    float ry = p.y - camY;
    float rz = p.z - camZ;

    if (rz <= NEAR_PLANE || rz > FAR_PLANE) {
        out.visible = false;
        out.x = out.y = 0.0f;
        out.z = rz;
        return out;
    }

    float invZ = fovScale / rz;
    out.x = (SCREEN_W * 0.5f) + (rx * invZ * (SCREEN_W * 0.5f));
    out.y = (SCREEN_H * 0.5f) - (ry * invZ * (SCREEN_H * 0.5f));
    out.z = rz;
    out.visible = (out.x > -420.0f && out.x < SCREEN_W + 420.0f &&
                   out.y > -420.0f && out.y < SCREEN_H + 420.0f);
    return out;
}

static void DrawQuad3D(GSGLOBAL* gsGlobal, const Vec3& v0, const Vec3& v1, const Vec3& v2, const Vec3& v3,
                       float camX, float camY, float camZ, float fovScale, u64 color, int zOrder) {
    ScreenPt s0 = Project3D(v0, camX, camY, camZ, fovScale);
    ScreenPt s1 = Project3D(v1, camX, camY, camZ, fovScale);
    ScreenPt s2 = Project3D(v2, camX, camY, camZ, fovScale);
    ScreenPt s3 = Project3D(v3, camX, camY, camZ, fovScale);

    if (!s0.visible || !s1.visible || !s2.visible || !s3.visible) return;

    gsKit_prim_quad_3d(gsGlobal,
        s0.x, s0.y, zOrder,
        s1.x, s1.y, zOrder,
        s3.x, s3.y, zOrder,
        s2.x, s2.y, zOrder,
        color);
}

static void DrawQuad3DGouraud(GSGLOBAL* gsGlobal,
                              const Vec3& v0, u64 c0,
                              const Vec3& v1, u64 c1,
                              const Vec3& v2, u64 c2,
                              const Vec3& v3, u64 c3,
                              float camX, float camY, float camZ, float fovScale, int zOrder) {
    ScreenPt s0 = Project3D(v0, camX, camY, camZ, fovScale);
    ScreenPt s1 = Project3D(v1, camX, camY, camZ, fovScale);
    ScreenPt s2 = Project3D(v2, camX, camY, camZ, fovScale);
    ScreenPt s3 = Project3D(v3, camX, camY, camZ, fovScale);

    if (!s0.visible || !s1.visible || !s2.visible || !s3.visible) return;

    gsKit_prim_quad_gouraud_3d(gsGlobal,
        s0.x, s0.y, zOrder,
        s1.x, s1.y, zOrder,
        s3.x, s3.y, zOrder,
        s2.x, s2.y, zOrder,
        c0, c1, c3, c2);
}

static void DrawGlossyBox3D(GSGLOBAL* gsGlobal, float cx, float cy, float cz, float w, float h, float d,
                            float camX, float camY, float camZ, float fovScale,
                            u64 colTopHighlight, u64 colTopBase, u64 colRear, u64 colSide, int zOrder) {
    float hw = w * 0.5f;
    float hh = h * 0.5f;
    float hd = d * 0.5f;

    Vec3 fbl = {cx - hw, cy - hh, cz - hd};
    Vec3 fbr = {cx + hw, cy - hh, cz - hd};
    Vec3 ftl = {cx - hw, cy + hh, cz - hd};
    Vec3 ftr = {cx + hw, cy + hh, cz - hd};

    Vec3 bbl = {cx - hw, cy - hh, cz + hd};
    Vec3 bbr = {cx + hw, cy - hh, cz + hd};
    Vec3 btl = {cx - hw, cy + hh, cz + hd};
    Vec3 btr = {cx + hw, cy + hh, cz + hd};

    DrawQuad3D(gsGlobal, bbl, bbr, btr, btl, camX, camY, camZ, fovScale, colRear, zOrder);

    if (camX < cx - hw) {
        DrawQuad3DGouraud(gsGlobal, bbl, colSide, fbl, colSide, ftl, colTopBase, btl, colTopBase, camX, camY, camZ, fovScale, zOrder);
    } else if (camX > cx + hw) {
        DrawQuad3DGouraud(gsGlobal, fbr, colSide, bbr, colSide, btr, colTopBase, ftr, colTopBase, camX, camY, camZ, fovScale, zOrder);
    }

    if (camY > cy + hh) {
        DrawQuad3DGouraud(gsGlobal, ftl, colTopBase, ftr, colTopHighlight, btr, colTopBase, btl, colTopHighlight, camX, camY, camZ, fovScale, zOrder);
    }

    DrawQuad3DGouraud(gsGlobal, fbl, colSide, fbr, colSide, ftr, colRear, ftl, colRear, camX, camY, camZ, fovScale, zOrder);
}

/*
 * Sculpted 3D Car Mesh in PS2 space:
 * Features a tapered/sloped front hood, angled windshield & fastback cabin,
 * flared wheel arches, distinct wheels, rear diffuser, taillights, and spoiler.
 */
static void DrawNFSCar3D(GSGLOBAL* gsGlobal, float x, float y, float z, float steerAngle,
                         float camX, float camY, float camZ, float fovScale,
                         int colorTheme, bool isBoosting, bool isBraking, bool isDrifting, int zOrder) {
    u64 paintHi, paintMid, paintDark, glassCol, neonCol;

    if (colorTheme == 0) {
        paintHi   = MakeColor(75, 185, 245);
        paintMid  = MakeColor(24, 105, 210);
        paintDark = MakeColor(10, 48, 125);
        glassCol  = MakeColor(16, 30, 56);
        neonCol   = MakeColor(0, 195, 240, 0x42);
    } else if (colorTheme == 1) {
        paintHi   = MakeColor(245, 165, 48);
        paintMid  = MakeColor(210, 90, 16);
        paintDark = MakeColor(135, 46, 8);
        glassCol  = MakeColor(22, 24, 36);
        neonCol   = MakeColor(235, 115, 20, 0x35);
    } else if (colorTheme == 2) {
        paintHi   = MakeColor(85, 230, 120);
        paintMid  = MakeColor(24, 170, 65);
        paintDark = MakeColor(10, 98, 35);
        glassCol  = MakeColor(18, 30, 26);
        neonCol   = MakeColor(25, 215, 95, 0x35);
    } else {
        paintHi   = MakeColor(205, 215, 230);
        paintMid  = MakeColor(135, 145, 160);
        paintDark = MakeColor(78, 86, 100);
        glassCol  = MakeColor(22, 26, 36);
        neonCol   = MakeColor(105, 120, 140, 0x25);
    }

    float yawOffset = steerAngle * 0.36f;
    float rollOffset = steerAngle * 0.22f;
    float bx = x + rollOffset;

    /* Ground contact shadow + underglow */
    Vec3 sh0 = {x - 1.35f, y + 0.01f, z - 2.35f};
    Vec3 sh1 = {x + 1.35f, y + 0.01f, z - 2.35f};
    Vec3 sh2 = {x + 1.35f, y + 0.01f, z + 2.35f};
    Vec3 sh3 = {x - 1.35f, y + 0.01f, z + 2.35f};
    DrawQuad3D(gsGlobal, sh0, sh1, sh2, sh3, camX, camY, camZ, fovScale, MakeColor(6, 9, 16, 0x65), zOrder);

    Vec3 u0 = {x - 1.22f, y + 0.03f, z - 2.10f};
    Vec3 u1 = {x + 1.22f, y + 0.03f, z - 2.10f};
    Vec3 u2 = {x + 1.22f, y + 0.03f, z + 2.10f};
    Vec3 u3 = {x - 1.22f, y + 0.03f, z + 2.10f};
    DrawQuad3D(gsGlobal, u0, u1, u2, u3, camX, camY, camZ, fovScale, neonCol, zOrder);

    /* Four wheels with slight front-wheel steering angle */
    u64 tireCol = MakeColor(16, 18, 22);
    u64 rimCol = MakeColor(195, 208, 225);
    float fSteer = steerAngle * 0.32f;

    DrawGlossyBox3D(gsGlobal, x - 1.00f, y + 0.34f, z - 1.32f, 0.34f, 0.68f, 0.80f, camX, camY, camZ, fovScale, tireCol, tireCol, tireCol, rimCol, zOrder);
    DrawGlossyBox3D(gsGlobal, x + 1.00f, y + 0.34f, z - 1.32f, 0.34f, 0.68f, 0.80f, camX, camY, camZ, fovScale, tireCol, tireCol, tireCol, rimCol, zOrder);
    DrawGlossyBox3D(gsGlobal, x - 0.98f + fSteer * 0.25f, y + 0.34f, z + 1.32f, 0.34f, 0.68f, 0.78f, camX, camY, camZ, fovScale, tireCol, tireCol, tireCol, rimCol, zOrder);
    DrawGlossyBox3D(gsGlobal, x + 0.98f + fSteer * 0.25f, y + 0.34f, z + 1.32f, 0.34f, 0.68f, 0.78f, camX, camY, camZ, fovScale, tireCol, tireCol, tireCol, rimCol, zOrder);

    /* Sculpted lower chassis & sloped hood (front nose slightly lower and narrower than rear) */
    float zRear = z - 2.08f;
    float zMid  = z + 0.25f;
    float zFront = z + 2.14f;

    float yLow = y + 0.26f;
    float yBeltRear = y + 0.84f;
    float yBeltFront = y + 0.72f;

    float wRear = 1.04f;
    float wFront = 0.92f + yawOffset * 0.25f;

    /* Rear face */
    Vec3 rBL = {bx - wRear, yLow, zRear};
    Vec3 rBR = {bx + wRear, yLow, zRear};
    Vec3 rTR = {bx + wRear, yBeltRear, zRear};
    Vec3 rTL = {bx - wRear, yBeltRear, zRear};
    DrawQuad3DGouraud(gsGlobal,
        rBL, paintDark, rBR, paintDark, rTR, paintMid, rTL, paintMid,
        camX, camY, camZ, fovScale, zOrder);

    /* Sloped 3D Hood from cabin base (zMid) down to front nose (zFront) */
    Vec3 hRL = {bx - wRear * 0.95f, yBeltRear, zMid};
    Vec3 hRR = {bx + wRear * 0.95f, yBeltRear, zMid};
    Vec3 hFL = {bx - wFront, yBeltFront, zFront};
    Vec3 hFR = {bx + wFront, yBeltFront, zFront};
    DrawQuad3DGouraud(gsGlobal,
        hRL, paintMid, hRR, paintMid, hFR, paintHi, hFL, paintHi,
        camX, camY, camZ, fovScale, zOrder);

    /* Front bumper / nose face */
    Vec3 nBL = {bx - wFront, yLow, zFront};
    Vec3 nBR = {bx + wFront, yLow, zFront};
    DrawQuad3DGouraud(gsGlobal,
        nBL, paintDark, nBR, paintDark, hFR, paintMid, hFL, paintMid,
        camX, camY, camZ, fovScale, zOrder);

    /* Left & Right sculpted side flanks */
    DrawQuad3DGouraud(gsGlobal,
        rBL, paintDark, nBL, paintDark, hFL, paintMid, rTL, paintMid,
        camX, camY, camZ, fovScale, zOrder);
    DrawQuad3DGouraud(gsGlobal,
        nBR, paintDark, rBR, paintDark, rTR, paintMid, hFR, paintMid,
        camX, camY, camZ, fovScale, zOrder);

    /* Sculpted 3D Greenhouse / Cabin (angled windshield + roof + fastback rear glass) */
    float cBackZ = z - 1.45f;
    float cRoofBackZ = z - 0.85f;
    float cRoofFrontZ = z + 0.45f;
    float cBaseFrontZ = z + 1.05f;

    float cBaseY = yBeltRear;
    float cRoofY = y + 1.24f;
    float cwBase = 0.82f;
    float cwRoof = 0.64f;

    /* Roof top */
    Vec3 rfBL = {bx - cwRoof, cRoofY, cRoofBackZ};
    Vec3 rfBR = {bx + cwRoof, cRoofY, cRoofBackZ};
    Vec3 rfFR = {bx + cwRoof, cRoofY, cRoofFrontZ};
    Vec3 rfFL = {bx - cwRoof, cRoofY, cRoofFrontZ};
    DrawQuad3DGouraud(gsGlobal,
        rfBL, paintMid, rfBR, paintMid, rfFR, paintHi, rfFL, paintHi,
        camX, camY, camZ, fovScale, zOrder);

    /* Windshield (sloped from hood to roof) */
    Vec3 wsFL = {bx - cwBase, cBaseY, cBaseFrontZ};
    Vec3 wsFR = {bx + cwBase, cBaseY, cBaseFrontZ};
    DrawQuad3DGouraud(gsGlobal,
        wsFL, glassCol, wsFR, glassCol, rfFR, paintHi, rfFL, paintHi,
        camX, camY, camZ, fovScale, zOrder);

    /* Fastback rear window */
    Vec3 rwBL = {bx - cwBase, cBaseY, cBackZ};
    Vec3 rwBR = {bx + cwBase, cBaseY, cBackZ};
    DrawQuad3DGouraud(gsGlobal,
        rwBL, glassCol, rfBL, paintMid, rfBR, paintMid, rwBR, glassCol,
        camX, camY, camZ, fovScale, zOrder);

    /* Side cabin windows */
    DrawQuad3DGouraud(gsGlobal,
        rwBL, glassCol, wsFL, glassCol, rfFL, glassCol, rfBL, glassCol,
        camX, camY, camZ, fovScale, zOrder);
    DrawQuad3DGouraud(gsGlobal,
        wsFR, glassCol, rwBR, glassCol, rfBR, glassCol, rfFR, glassCol,
        camX, camY, camZ, fovScale, zOrder);

    /* Racing stripe along hood & roof */
    u64 stripeCol = (colorTheme == 0) ? MakeColor(220, 232, 245) : MakeColor(28, 30, 36);
    DrawGlossyBox3D(gsGlobal, bx + yawOffset * 0.12f, y + 0.82f, z + 1.10f, 0.30f, 0.03f, 1.55f,
                    camX, camY, camZ, fovScale, stripeCol, stripeCol, stripeCol, stripeCol, zOrder);

    /* Rear GT Wing / Spoiler on custom street cars */
    if (colorTheme <= 2) {
        u64 carbonCol = MakeColor(24, 26, 32);
        DrawGlossyBox3D(gsGlobal, bx - 0.66f, y + 0.98f, z - 1.92f, 0.09f, 0.30f, 0.24f,
                        camX, camY, camZ, fovScale, carbonCol, carbonCol, carbonCol, carbonCol, zOrder);
        DrawGlossyBox3D(gsGlobal, bx + 0.66f, y + 0.98f, z - 1.92f, 0.09f, 0.30f, 0.24f,
                        camX, camY, camZ, fovScale, carbonCol, carbonCol, carbonCol, carbonCol, zOrder);
        DrawGlossyBox3D(gsGlobal, bx, y + 1.16f, z - 1.92f, 2.04f, 0.08f, 0.34f,
                        camX, camY, camZ, fovScale, paintHi, paintMid, paintMid, carbonCol, zOrder);
    }

    /* Taillights + Brake lights */
    u64 tailOuter = isBraking ? MakeColor(245, 245, 250) : MakeColor(225, 22, 36);
    u64 tailInner = isBraking ? MakeColor(235, 85, 90)  : MakeColor(235, 130, 35);
    DrawGlossyBox3D(gsGlobal, bx - 0.66f, y + 0.64f, z - 2.11f, 0.52f, 0.15f, 0.05f,
                    camX, camY, camZ, fovScale, tailOuter, tailOuter, tailOuter, tailOuter, zOrder);
    DrawGlossyBox3D(gsGlobal, bx + 0.66f, y + 0.64f, z - 2.11f, 0.52f, 0.15f, 0.05f,
                    camX, camY, camZ, fovScale, tailOuter, tailOuter, tailOuter, tailOuter, zOrder);
    DrawGlossyBox3D(gsGlobal, bx - 0.66f, y + 0.64f, z - 2.13f, 0.20f, 0.07f, 0.04f,
                    camX, camY, camZ, fovScale, tailInner, tailInner, tailInner, tailInner, zOrder);
    DrawGlossyBox3D(gsGlobal, bx + 0.66f, y + 0.64f, z - 2.13f, 0.20f, 0.07f, 0.04f,
                    camX, camY, camZ, fovScale, tailInner, tailInner, tailInner, tailInner, zOrder);

    /* Drift tire smoke & sparks */
    if (isDrifting && fabsf(steerAngle) > 0.22f) {
        u64 smokeCol = MakeColor(180, 190, 205, 0x35);
        u64 sparkCol = MakeColor(235, 175, 40);
        float sideSign = (steerAngle > 0) ? -1.0f : 1.0f;
        for (int s = 0; s < 3; s++) {
            float ox = sideSign * (0.85f + (s * 0.18f));
            float oy = 0.16f + (rand() % 6) * 0.09f;
            float oz = -1.45f - (s * 0.45f);
            DrawGlossyBox3D(gsGlobal, x + ox, y + oy, z + oz, 0.30f, 0.26f, 0.42f,
                            camX, camY, camZ, fovScale, smokeCol, smokeCol, smokeCol, smokeCol, zOrder);
        }
        DrawGlossyBox3D(gsGlobal, x + sideSign * 0.95f, y + 0.14f, z - 1.55f, 0.14f, 0.14f, 0.32f,
                        camX, camY, camZ, fovScale, sparkCol, sparkCol, sparkCol, sparkCol, zOrder);
    }

    /* Nitrous twin exhaust flames */
    if (isBoosting) {
        u64 n2oCore  = MakeColor(185, 235, 248);
        u64 n2oOuter = MakeColor(20, 155, 235);
        float fLen = 0.85f + ((rand() % 12) * 0.10f);
        DrawGlossyBox3D(gsGlobal, bx - 0.50f, y + 0.34f, z - 2.14f - fLen * 0.5f, 0.24f, 0.24f, fLen,
                        camX, camY, camZ, fovScale, n2oOuter, n2oCore, n2oOuter, n2oOuter, zOrder);
        DrawGlossyBox3D(gsGlobal, bx + 0.50f, y + 0.34f, z - 2.14f - fLen * 0.5f, 0.24f, 0.24f, fLen,
                        camX, camY, camZ, fovScale, n2oOuter, n2oCore, n2oOuter, n2oOuter, zOrder);
    }
}

static void DrawChar5x7(GSGLOBAL* gsGlobal, char c, float x, float y, float scale, u64 col) {
    static const u8 font5x7[][7] = {
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
        {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
        {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
        {0x00,0x04,0x04,0x00,0x04,0x04,0x00},
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
        {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},
        {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
        {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
        {0x11,0x11,0x19,0x15,0x13,0x11,0x11},
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
        {0x11,0x11,0x11,0x15,0x15,0x15,0x0A},
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
        {0x11,0x11,0x11,0x0A,0x04,0x04,0x04},
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}
    };

    int idx = 0;
    if (c == ' ') idx = 0;
    else if (c == '!') idx = 1;
    else if (c == '-') idx = 2;
    else if (c == ':') idx = 3;
    else if (c >= '0' && c <= '9') idx = 4 + (c - '0');
    else if (c >= 'A' && c <= 'Z') idx = 14 + (c - 'A');
    else if (c >= 'a' && c <= 'z') idx = 14 + (c - 'a');
    else return;

    for (int row = 0; row < 7; row++) {
        u8 line = font5x7[idx][row];
        for (int colBit = 0; colBit < 5; colBit++) {
            if (line & (0x10 >> colBit)) {
                float px = x + colBit * scale;
                float py = y + row * scale;
                gsKit_prim_sprite(gsGlobal, px, py, px + scale, py + scale, 12, col);
            }
        }
    }
}

static void DrawTextHUD(GSGLOBAL* gsGlobal, const char* str, float x, float y, float scale, u64 col) {
    float cursorX = x;
    while (*str) {
        DrawChar5x7(gsGlobal, *str, cursorX, y, scale, col);
        cursorX += 6.0f * scale;
        str++;
    }
}

static void DrawNFSTachometer(GSGLOBAL* gsGlobal, float speed, float nitroEnergy, bool isBoosting) {
    float cx = SCREEN_W - 88.0f;
    float cy = SCREEN_H - 76.0f;
    float radius = 56.0f;

    gsKit_prim_sprite(gsGlobal, cx - 68, cy - 64, cx + 68, cy + 56, 10, MakeColor(12, 18, 32, 0x70));

    int kmh = (int)(speed * 1.75f);
    int gear = 1;
    float rpmRatio = 0.2f;

    if (kmh < 55)       { gear = 1; rpmRatio = 0.25f + (kmh / 55.0f) * 0.70f; }
    else if (kmh < 105) { gear = 2; rpmRatio = 0.35f + ((kmh - 55) / 50.0f) * 0.62f; }
    else if (kmh < 160) { gear = 3; rpmRatio = 0.40f + ((kmh - 105) / 55.0f) * 0.58f; }
    else if (kmh < 215) { gear = 4; rpmRatio = 0.45f + ((kmh - 160) / 55.0f) * 0.52f; }
    else if (kmh < 275) { gear = 5; rpmRatio = 0.50f + ((kmh - 215) / 60.0f) * 0.48f; }
    else                { gear = 6; rpmRatio = 0.55f + ClampF((kmh - 275) / 75.0f, 0.0f, 0.45f); }

    for (int t = 0; t <= 24; t++) {
        float frac = (float)t / 24.0f;
        float angle = -2.35f + frac * 3.85f;
        float x0 = cx + sinf(angle) * (radius - 10.0f);
        float y0 = cy - cosf(angle) * (radius - 10.0f);
        float x1 = cx + sinf(angle) * radius;
        float y1 = cy - cosf(angle) * radius;

        u64 tickCol;
        if (frac <= rpmRatio) {
            tickCol = (t >= 19) ? MakeColor(235, 35, 55) : (isBoosting ? MakeColor(40, 215, 240) : MakeColor(0, 175, 235));
        } else {
            tickCol = (t >= 19) ? MakeColor(80, 20, 30) : MakeColor(35, 50, 75);
        }
        gsKit_prim_line(gsGlobal, x0, y0, x1, y1, 11, tickCol);
    }

    float needleAngle = -2.35f + rpmRatio * 3.85f;
    float nx = cx + sinf(needleAngle) * (radius - 6.0f);
    float ny = cy - cosf(needleAngle) * (radius - 6.0f);
    u64 needleCol = (rpmRatio > 0.85f) ? MakeColor(235, 45, 65) : MakeColor(235, 175, 40);
    gsKit_prim_line(gsGlobal, cx, cy, nx, ny, 12, needleCol);

    char gBuf[8];
    sprintf(gBuf, "%d", gear);
    u64 gearCol = (rpmRatio > 0.88f) ? MakeColor(235, 50, 70) : MakeColor(70, 215, 240);
    DrawTextHUD(gsGlobal, gBuf, cx - 6, cy - 22, 3.0f, gearCol);

    char sBuf[16];
    sprintf(sBuf, "%03d", kmh);
    DrawTextHUD(gsGlobal, sBuf, cx - 22, cy + 16, 2.8f, MakeColor(230, 240, 250));
    DrawTextHUD(gsGlobal, "KMH", cx - 16, cy + 38, 1.6f, MakeColor(135, 175, 215));

    float barX = cx - 62.0f;
    float barTop = cy - 48.0f;
    float barBot = cy + 44.0f;
    float barH = barBot - barTop;
    gsKit_prim_sprite(gsGlobal, barX, barTop, barX + 10, barBot, 11, MakeColor(15, 25, 45));
    float fillH = (nitroEnergy / 100.0f) * barH;
    u64 n2oCol = isBoosting ? MakeColor(120, 230, 245) : MakeColor(0, 170, 235);
    gsKit_prim_sprite(gsGlobal, barX + 1, barBot - fillH, barX + 9, barBot, 12, n2oCol);
    DrawTextHUD(gsGlobal, "N2O", barX - 4, barBot + 5, 1.4f, MakeColor(0, 200, 235));
}

static void InitDualShock2() {
    SifInitRpc(0);
    while (!SifIopReset("", 0)) {};
    while (!SifIopSync()) {};
    SifInitRpc(0);
    sbv_patch_enable_lmb();
    sbv_patch_disable_prefix_check();

    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf);

    int retries = 0;
    while (retries < 60) {
        int state = padGetState(0, 0);
        if (state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1) {
            padSetMainMode(0, 0, 1, 3);
            actuators = padInfoAct(0, 0, -1, 0);
            if (actuators != 0) {
                actAlign[0] = 0;
                actAlign[1] = 1;
                for (int i = 2; i < 6; i++) actAlign[i] = 0xff;
                padSetActAlign(0, 0, actAlign);
            }
            break;
        }
        retries++;
    }
}

static void SetRumble(u8 smallMotor, u8 largeMotor) {
    if (actuators != 0) {
        char actDirect[6] = { (char)smallMotor, (char)largeMotor, 0, 0, 0, 0 };
        padSetActDirect(0, 0, actDirect);
    }
}

int main() {
    InitDualShock2();

    GSGLOBAL* gsGlobal = gsKit_init_global();
    gsGlobal->Mode = GS_MODE_NTSC;
    gsGlobal->Interlace = GS_INTERLACED;
    gsGlobal->Field = GS_FIELD;
    gsGlobal->Width = SCREEN_W;
    gsGlobal->Height = SCREEN_H;
    gsGlobal->PSM = GS_PSM_CT24;
    gsGlobal->PSMZ = GS_PSMZ_16S;
    gsGlobal->ZBuffering = GS_SETTING_OFF;
    gsGlobal->DoubleBuffering = GS_SETTING_ON;
    gsGlobal->PrimAlphaEnable = GS_SETTING_ON;

    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);

    gsKit_init_screen(gsGlobal);
    gsKit_mode_switch(gsGlobal, GS_ONESHOT);

    RaceWorld world;
    memset(&world, 0, sizeof(RaceWorld));
    world.gameState = STATE_TITLE;
    world.bestScore = 0;

    for (int l = 0; l < MAX_LINES; l++) {
        world.speedLines[l].x = (l % 2 == 0) ? (float)(rand() % 110) : (float)(SCREEN_W - (rand() % 110));
        world.speedLines[l].y = (float)(rand() % SCREEN_H);
        world.speedLines[l].len = 25.0f + (rand() % 35);
        world.speedLines[l].speed = 18.0f + (rand() % 16);
    }

    ResetRace(&world);

    struct padButtonStatus buttons;
    u32 padData = 0;
    u32 prevPadData = 0;

    while (1) {
        world.frameCounter++;
        float dt = 0.0166f;

        int state = padGetState(0, 0);
        float rawSteer = 0.0f;
        float throttleInput = 0.0f;
        float brakeInput = 0.0f;
        bool nitroPressed = false;
        bool driftPressed = false;
        bool startPressed = false;
        bool padConnected = (state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1);

        prevPadData = padData;
        padData = 0;

        if (padConnected) {
            if (padRead(0, 0, &buttons) != 0) {
                padData = 0xffff ^ buttons.btns;

                if (padData & PAD_LEFT)  rawSteer -= 1.0f;
                if (padData & PAD_RIGHT) rawSteer += 1.0f;

                float lx = ((float)buttons.ljoy_h - 128.0f) / 128.0f;
                if (fabsf(lx) > 0.14f) {
                    float sign = (lx > 0.0f) ? 1.0f : -1.0f;
                    float norm = (fabsf(lx) - 0.14f) / 0.86f;
                    rawSteer = sign * (norm * norm * 0.35f + norm * 0.65f);
                }

                if ((padData & PAD_CROSS) || (padData & PAD_R2) || (padData & PAD_UP)) throttleInput = 1.0f;
                if ((padData & PAD_SQUARE) || (padData & PAD_L2) || (padData & PAD_DOWN)) brakeInput = 1.0f;
                if ((padData & PAD_R1) || (padData & PAD_L1)) driftPressed = true;
                if ((padData & PAD_CIRCLE) || (padData & PAD_TRIANGLE)) nitroPressed = true;

                if ((padData & PAD_START) && !(prevPadData & PAD_START)) startPressed = true;
                if ((padData & PAD_CROSS) && !(prevPadData & PAD_CROSS) && world.gameState != STATE_RACING) startPressed = true;
            }
        }

        if (!padConnected && world.gameState == STATE_TITLE && world.frameCounter > 180) {
            world.gameState = STATE_RACING;
            world.speed = 92.0f;
        }

        bool isBoosting = false;
        bool isDrifting = false;
        u8 rumbleSmall = 0;
        u8 rumbleLarge = 0;

        world.roadCurve = sinf(world.trackDistance * 0.0065f) * 1.6f + cosf(world.trackDistance * 0.0030f) * 0.9f;
        world.roadHill  = sinf(world.trackDistance * 0.0085f) * 1.0f;

        if (world.gameState == STATE_TITLE) {
            world.trackDistance += 55.0f * dt;
            world.trackScroll += 55.0f * dt;
            if (world.trackScroll >= 8.0f) world.trackScroll -= 8.0f;
            world.playerX = sinf(world.frameCounter * 0.025f) * 2.2f;
            world.steerSmooth = cosf(world.frameCounter * 0.025f) * 0.45f;
            world.speed = 105.0f;
            SetRumble(0, 0);

            if (startPressed) {
                ResetRace(&world);
                world.gameState = STATE_COUNTDOWN;
                world.stateTimer = 2.0f;
            }
        }
        else if (world.gameState == STATE_COUNTDOWN) {
            world.stateTimer -= dt;
            if (throttleInput > 0.0f) {
                rumbleSmall = 1;
                world.camShake = 0.02f;
            }
            SetRumble(rumbleSmall, 0);
            if (world.stateTimer <= 0.0f) {
                world.gameState = STATE_RACING;
                if (throttleInput > 0.0f) {
                    world.speed = 98.0f;
                    TriggerPopup(&world, "PERFECT LAUNCH +250!");
                    world.score += 250;
                } else {
                    world.speed = 70.0f;
                }
            }
        }
        else if (world.gameState == STATE_RACING) {
            float steerResp = driftPressed ? 0.25f : 0.16f;
            world.steerSmooth += (rawSteer - world.steerSmooth) * steerResp;

            if (nitroPressed && world.nitroEnergy > 1.5f) {
                isBoosting = true;
                world.nitroEnergy -= 0.35f;
                world.speed += (185.0f - world.speed) * 0.07f;
                rumbleSmall = 1;
                world.camShake = 0.04f;
            } else {
                world.nitroEnergy = ClampF(world.nitroEnergy + 0.15f, 0.0f, 100.0f);
                if (throttleInput > 0.0f) {
                    world.speed += (142.0f - world.speed) * 0.045f;
                } else if (brakeInput > 0.0f) {
                    world.speed += (30.0f - world.speed) * 0.09f;
                } else {
                    world.speed += (80.0f - world.speed) * 0.02f;
                }
            }

            if (driftPressed && world.speed > 70.0f && fabsf(world.steerSmooth) > 0.24f) {
                isDrifting = true;
                rumbleSmall = 1;
                world.nitroEnergy = ClampF(world.nitroEnergy + 0.25f, 0.0f, 100.0f);
                world.score += 2;
            }

            float centrifugalPull = -world.roadCurve * (world.speed / 150.0f) * 2.0f;
            float turnAuthority = isDrifting ? 18.0f : 14.0f;
            float targetVelX = (world.steerSmooth * turnAuthority) + centrifugalPull;
            world.playerVelX += (targetVelX - world.playerVelX) * 0.20f;
            world.playerX += world.playerVelX * dt;

            if (world.playerX < -4.6f) {
                world.playerX = -4.6f;
                world.playerVelX = 2.4f;
                world.speed *= 0.97f;
                rumbleLarge = 120;
            } else if (world.playerX > 4.6f) {
                world.playerX = 4.6f;
                world.playerVelX = -2.4f;
                world.speed *= 0.97f;
                rumbleLarge = 120;
            }

            world.trackDistance += world.speed * dt;
            world.trackScroll += world.speed * dt;
            if (world.trackScroll >= 8.0f) world.trackScroll -= 8.0f;

            if (world.comboTimer > 0) {
                world.comboTimer--;
                if (world.comboTimer == 0) world.comboCount = 0;
            }
            if (world.popupTimer > 0) world.popupTimer--;

            int mult = 1 + (world.comboCount / 2);
            world.score += (int)(world.speed * 0.065f * mult);

            if (world.crashFlash > 0) {
                world.crashFlash--;
                rumbleLarge = 200;
            }
            if (world.camShake > 0.0f) world.camShake *= 0.85f;

            for (int i = 0; i < MAX_TRAFFIC; i++) {
                world.traffic[i].x += (world.traffic[i].targetX - world.traffic[i].x) * 0.03f;
                world.traffic[i].z -= (world.speed - world.traffic[i].speed) * dt;

                if (!world.traffic[i].overtaken && world.traffic[i].z < 7.2f) {
                    world.traffic[i].overtaken = true;
                    float distX = fabsf(world.traffic[i].x - world.playerX);
                    if (distX < 2.75f) {
                        world.comboCount++;
                        world.comboTimer = 180;
                        int bonus = 150 * world.comboCount;
                        world.score += bonus;
                        world.nitroEnergy = ClampF(world.nitroEnergy + 14.0f, 0.0f, 100.0f);
                        char msg[36];
                        sprintf(msg, "CLOSE CALL +%d!", bonus);
                        TriggerPopup(&world, msg);
                    }
                }

                if (world.traffic[i].z < 3.0f) {
                    world.traffic[i].z = 165.0f + (rand() % 40);
                    int lane = (rand() % 3) - 1;
                    world.traffic[i].x = lane * 3.4f;
                    world.traffic[i].targetX = ((rand() % 3) - 1) * 3.4f;
                    world.traffic[i].speed = 32.0f + (rand() % 24);
                    world.traffic[i].colorType = 1 + (rand() % 3);
                    world.traffic[i].overtaken = false;
                }

                float dz = fabsf(world.traffic[i].z - 8.5f);
                float dx = fabsf(world.traffic[i].x - world.playerX);
                if (dz < 3.1f && dx < 1.55f) {
                    world.speed = 48.0f;
                    world.crashFlash = 10;
                    world.camShake = 0.20f;
                    world.comboCount = 0;
                    world.shieldHP -= 15.0f;
                    world.traffic[i].z += 22.0f;
                    TriggerPopup(&world, "BUMP! SHIELD -15%");
                    if (world.shieldHP <= 0.0f) {
                        world.shieldHP = 0.0f;
                        if (world.score > world.bestScore) world.bestScore = world.score;
                        world.gameState = STATE_GAMEOVER;
                    }
                }
            }

            SetRumble(rumbleSmall, rumbleLarge);
        }
        else if (world.gameState == STATE_GAMEOVER) {
            SetRumble(0, 0);
            if (startPressed) {
                ResetRace(&world);
                world.gameState = STATE_COUNTDOWN;
                world.stateTimer = 2.0f;
            }
        }

        float shakeX = (world.camShake > 0.005f) ? (((rand() % 100) - 50) * 0.01f * world.camShake) : 0.0f;
        float shakeY = (world.camShake > 0.005f) ? (((rand() % 100) - 50) * 0.01f * world.camShake) : 0.0f;
        float camX = world.playerX * 0.65f + shakeX;
        float camY = 3.20f + shakeY;
        float camZ = 0.0f;
        float fovScale = 1.25f - (world.speed / 220.0f) * 0.20f;

        gsKit_clear(gsGlobal, MakeColor(8, 14, 28));

        gsKit_prim_sprite(gsGlobal, 0, 0, SCREEN_W, SCREEN_H * 0.54f, 1, MakeColor(14, 28, 58));

        float moonX = SCREEN_W * 0.72f - (camX * 5.0f) - (world.roadCurve * 12.0f);
        float moonY = SCREEN_H * 0.22f - (world.roadHill * 5.0f);
        gsKit_prim_sprite(gsGlobal, moonX - 18, moonY - 18, moonX + 18, moonY + 18, 1, MakeColor(215, 228, 245));

        for (int b = -7; b <= 7; b++) {
            float bx = (SCREEN_W * 0.5f) + (b * 68.0f) - (camX * 12.0f) - (world.roadCurve * 20.0f);
            float bBaseY = SCREEN_H * 0.51f - (world.roadHill * 4.0f);
            float bW = 46.0f;
            float bH = 50.0f + ((abs(b * 7) % 5) * 20.0f);
            float bTopY = bBaseY - bH;

            u64 bldgCol = (b % 2 == 0) ? MakeColor(12, 20, 40) : MakeColor(16, 26, 52);
            gsKit_prim_sprite(gsGlobal, bx - bW * 0.5f, bTopY, bx + bW * 0.5f, bBaseY, 1, bldgCol);

            u64 winCol = (abs(b) % 3 == 0) ? MakeColor(40, 185, 235) : MakeColor(225, 190, 95);
            for (float wy = bTopY + 8.0f; wy < bBaseY - 10.0f; wy += 12.0f) {
                for (float wx = bx - bW * 0.35f; wx <= bx + bW * 0.35f; wx += 11.0f) {
                    if (((int)(wx + wy + b) % 3) != 0) {
                        gsKit_prim_sprite(gsGlobal, wx, wy, wx + 4.0f, wy + 5.0f, 1, winCol);
                    }
                }
            }
        }

        const int NUM_SEGMENTS = 24;
        const float SEG_LEN = 8.0f;

        for (int i = NUM_SEGMENTS - 1; i >= 0; i--) {
            float z0 = (i * SEG_LEN) - world.trackScroll + 3.0f;
            float z1 = z0 + SEG_LEN;
            if (z1 <= NEAR_PLANE) continue;
            if (z0 < NEAR_PLANE) z0 = NEAR_PLANE + 0.05f;

            float cx0 = GetCurveOffset(z0, world.roadCurve);
            float cx1 = GetCurveOffset(z1, world.roadCurve);
            float cy0 = GetHillOffset(z0, world.roadHill);
            float cy1 = GetHillOffset(z1, world.roadHill);

            int worldSegIdx = i + (int)(world.trackDistance / SEG_LEN);
            bool alt = (worldSegIdx % 2 == 0);
            bool inTunnel = ((worldSegIdx / 20) % 2 == 1);

            u64 groundCol = alt ? MakeColor(10, 16, 30) : MakeColor(14, 20, 36);
            DrawQuad3D(gsGlobal,
                {cx0 - 55.0f, cy0, z0}, {cx0 + 55.0f, cy0, z0},
                {cx1 + 55.0f, cy1, z1}, {cx1 - 55.0f, cy1, z1},
                camX, camY, camZ, fovScale, groundCol, 2);

            u64 edgeAsphalt = alt ? MakeColor(26, 32, 46) : MakeColor(32, 38, 54);
            u64 centerRoad  = alt ? MakeColor(42, 52, 72) : MakeColor(48, 60, 82);

            DrawQuad3DGouraud(gsGlobal,
                {cx0 - 5.8f, cy0 + 0.01f, z0}, edgeAsphalt,
                {cx0,        cy0 + 0.01f, z0}, centerRoad,
                {cx1,        cy1 + 0.01f, z1}, centerRoad,
                {cx1 - 5.8f, cy1 + 0.01f, z1}, edgeAsphalt,
                camX, camY, camZ, fovScale, 2);

            DrawQuad3DGouraud(gsGlobal,
                {cx0,        cy0 + 0.01f, z0}, centerRoad,
                {cx0 + 5.8f, cy0 + 0.01f, z0}, edgeAsphalt,
                {cx1 + 5.8f, cy1 + 0.01f, z1}, edgeAsphalt,
                {cx1,        cy1 + 0.01f, z1}, centerRoad,
                camX, camY, camZ, fovScale, 2);

            u64 curbCol = alt ? MakeColor(0, 175, 235) : MakeColor(215, 225, 238);
            DrawQuad3D(gsGlobal,
                {cx0 - 6.3f, cy0 + 0.02f, z0}, {cx0 - 5.8f, cy0 + 0.02f, z0},
                {cx1 - 5.8f, cy1 + 0.02f, z1}, {cx1 - 6.3f, cy1 + 0.02f, z1},
                camX, camY, camZ, fovScale, curbCol, 2);
            DrawQuad3D(gsGlobal,
                {cx0 + 5.8f, cy0 + 0.02f, z0}, {cx0 + 6.3f, cy0 + 0.02f, z0},
                {cx1 + 6.3f, cy1 + 0.02f, z1}, {cx1 + 5.8f, cy1 + 0.02f, z1},
                camX, camY, camZ, fovScale, curbCol, 2);

            u64 wallCol = inTunnel ? MakeColor(36, 44, 60) : (alt ? MakeColor(62, 72, 92) : MakeColor(76, 86, 108));
            float wallH = inTunnel ? 4.8f : 0.95f;
            DrawQuad3D(gsGlobal,
                {cx0 - 6.5f, cy0 + 0.0f, z0}, {cx0 - 6.5f, cy0 + wallH, z0},
                {cx1 - 6.5f, cy1 + wallH, z1}, {cx1 - 6.5f, cy1 + 0.0f, z1},
                camX, camY, camZ, fovScale, wallCol, 3);
            DrawQuad3D(gsGlobal,
                {cx0 + 6.5f, cy0 + 0.0f, z0}, {cx0 + 6.5f, cy0 + wallH, z0},
                {cx1 + 6.5f, cy1 + wallH, z1}, {cx1 + 6.5f, cy1 + 0.0f, z1},
                camX, camY, camZ, fovScale, wallCol, 3);

            if (alt) {
                u64 laneCol = MakeColor(220, 230, 242);
                DrawQuad3D(gsGlobal,
                    {cx0 - 2.0f, cy0 + 0.02f, z0 + 1.0f}, {cx0 - 1.8f, cy0 + 0.02f, z0 + 1.0f},
                    {cx1 - 1.8f, cy1 + 0.02f, z1 - 1.0f}, {cx1 - 2.0f, cy1 + 0.02f, z1 - 1.0f},
                    camX, camY, camZ, fovScale, laneCol, 2);
                DrawQuad3D(gsGlobal,
                    {cx0 + 1.8f, cy0 + 0.02f, z0 + 1.0f}, {cx0 + 2.0f, cy0 + 0.02f, z0 + 1.0f},
                    {cx1 + 2.0f, cy1 + 0.02f, z1 - 1.0f}, {cx1 + 1.8f, cy1 + 0.02f, z1 - 1.0f},
                    camX, camY, camZ, fovScale, laneCol, 2);
            }

            if (!inTunnel && (worldSegIdx % 4 == 0)) {
                u64 poleCol = MakeColor(78, 88, 108);
                u64 lampCol = MakeColor(235, 205, 135);
                DrawGlossyBox3D(gsGlobal, cx0 - 7.1f, cy0 + 2.8f, z0 + 2.0f, 0.25f, 5.6f, 0.25f,
                                camX, camY, camZ, fovScale, poleCol, poleCol, poleCol, poleCol, 3);
                DrawGlossyBox3D(gsGlobal, cx0 + 7.1f, cy0 + 2.8f, z0 + 2.0f, 0.25f, 5.6f, 0.25f,
                                camX, camY, camZ, fovScale, poleCol, poleCol, poleCol, poleCol, 3);

                DrawGlossyBox3D(gsGlobal, cx0 - 5.6f, cy0 + 5.5f, z0 + 2.0f, 2.8f, 0.16f, 0.22f,
                                camX, camY, camZ, fovScale, lampCol, lampCol, lampCol, lampCol, 3);
                DrawGlossyBox3D(gsGlobal, cx0 + 5.6f, cy0 + 5.5f, z0 + 2.0f, 2.8f, 0.16f, 0.22f,
                                camX, camY, camZ, fovScale, lampCol, lampCol, lampCol, lampCol, 3);
            }
        }

        for (int i = 0; i < MAX_TRAFFIC - 1; i++) {
            for (int j = 0; j < MAX_TRAFFIC - i - 1; j++) {
                if (world.traffic[j].z < world.traffic[j + 1].z) {
                    TrafficCar tmp = world.traffic[j];
                    world.traffic[j] = world.traffic[j + 1];
                    world.traffic[j + 1] = tmp;
                }
            }
        }

        for (int i = 0; i < MAX_TRAFFIC; i++) {
            float tz = world.traffic[i].z;
            float tx = world.traffic[i].x + GetCurveOffset(tz, world.roadCurve);
            float ty = GetHillOffset(tz, world.roadHill);
            DrawNFSCar3D(gsGlobal, tx, ty, tz, 0.0f,
                         camX, camY, camZ, fovScale, world.traffic[i].colorType, false, false, false, 4);
        }

        float pz = 8.5f;
        float px = world.playerX + GetCurveOffset(pz, world.roadCurve);
        float py = GetHillOffset(pz, world.roadHill);
        DrawNFSCar3D(gsGlobal, px, py, pz, world.steerSmooth,
                     camX, camY, camZ, fovScale, 0, isBoosting, (brakeInput > 0.0f), isDrifting, 5);

        if (world.speed > 125.0f) {
            u64 streakCol = isBoosting ? MakeColor(90, 210, 240, 0x45) : MakeColor(185, 205, 225, 0x28);
            for (int l = 0; l < MAX_LINES; l++) {
                world.speedLines[l].y += world.speedLines[l].speed * (world.speed / 130.0f);
                if (world.speedLines[l].y > SCREEN_H) {
                    world.speedLines[l].y = -40.0f;
                    world.speedLines[l].x = (l % 2 == 0) ? (float)(rand() % 95) : (float)(SCREEN_W - (rand() % 95));
                }
                gsKit_prim_line(gsGlobal, world.speedLines[l].x, world.speedLines[l].y,
                                world.speedLines[l].x, world.speedLines[l].y + world.speedLines[l].len, 8, streakCol);
            }
        }

        if (world.crashFlash > 0) {
            gsKit_prim_sprite(gsGlobal, 0, 0, SCREEN_W, SCREEN_H, 9, MakeColor(220, 25, 25, 0x28));
        }

        char buf[64];

        if (world.gameState == STATE_TITLE) {
            gsKit_prim_sprite(gsGlobal, 55, 65, SCREEN_W - 55, 235, 9, MakeColor(10, 16, 34, 0x72));
            DrawTextHUD(gsGlobal, "NEED FOR SPEED 3D", 115, 88, 4.0f, MakeColor(0, 200, 240));
            DrawTextHUD(gsGlobal, "PS2 UNDERGROUND EDITION", 135, 132, 2.8f, MakeColor(235, 175, 45));
            if ((world.frameCounter / 20) % 2 == 0) {
                DrawTextHUD(gsGlobal, "PRESS START OR X TO RACE", 142, 190, 2.5f, MakeColor(235, 242, 250));
            }
            DrawTextHUD(gsGlobal, "X:GAS  SQ:BRAKE  R1:DRIFT  O:N2O", 115, SCREEN_H - 38, 2.0f, MakeColor(180, 210, 240));
        }
        else if (world.gameState == STATE_COUNTDOWN) {
            int sec = (int)ceilf(world.stateTimer);
            if (sec < 1) sec = 1;
            sprintf(buf, "%d", sec);
            DrawTextHUD(gsGlobal, buf, SCREEN_W * 0.5f - 18, SCREEN_H * 0.34f, 8.0f, MakeColor(0, 210, 240));
            DrawTextHUD(gsGlobal, "HOLD X FOR LAUNCH BOOST!", 145, SCREEN_H * 0.34f + 68, 2.4f, MakeColor(235, 195, 50));
        }
        else if (world.gameState == STATE_RACING) {
            sprintf(buf, "STYLE PTS %d", world.score);
            DrawTextHUD(gsGlobal, buf, 22, 20, 2.4f, MakeColor(230, 240, 250));

            if (world.comboCount > 0) {
                sprintf(buf, "X%d STREAK", world.comboCount + 1);
                DrawTextHUD(gsGlobal, buf, 22, 46, 2.4f, MakeColor(0, 215, 240));
            }

            if (world.popupTimer > 0) {
                DrawTextHUD(gsGlobal, world.popupText, SCREEN_W * 0.5f - 125, 88, 2.5f, MakeColor(235, 200, 50));
            }

            DrawTextHUD(gsGlobal, "INTEGRITY", SCREEN_W - 185, 20, 1.9f, MakeColor(190, 215, 240));
            gsKit_prim_sprite(gsGlobal, SCREEN_W - 185, 38, SCREEN_W - 22, 52, 9, MakeColor(15, 20, 35, 0x72));
            float hpW = (world.shieldHP / 100.0f) * 159.0f;
            u64 hpCol = (world.shieldHP > 35.0f) ? MakeColor(0, 195, 235) : MakeColor(235, 45, 55);
            gsKit_prim_sprite(gsGlobal, SCREEN_W - 183, 40, SCREEN_W - 183 + hpW, 50, 10, hpCol);

            DrawNFSTachometer(gsGlobal, world.speed, world.nitroEnergy, isBoosting);
        }
        else if (world.gameState == STATE_GAMEOVER) {
            gsKit_prim_sprite(gsGlobal, 90, 95, SCREEN_W - 90, 315, 9, MakeColor(10, 16, 34, 0x75));
            DrawTextHUD(gsGlobal, "TOTALED!", 205, 118, 4.5f, MakeColor(235, 45, 65));
            sprintf(buf, "STYLE POINTS: %d", world.score);
            DrawTextHUD(gsGlobal, buf, 160, 175, 2.8f, MakeColor(235, 242, 250));
            sprintf(buf, "BEST RECORD:  %d", world.bestScore);
            DrawTextHUD(gsGlobal, buf, 160, 208, 2.8f, MakeColor(0, 210, 240));
            if ((world.frameCounter / 20) % 2 == 0) {
                DrawTextHUD(gsGlobal, "PRESS START TO RACE AGAIN", 132, 262, 2.5f, MakeColor(235, 205, 50));
            }
        }

        gsKit_queue_exec(gsGlobal);
        gsKit_sync_flip(gsGlobal);
    }

    return 0;
}
