#include <mod/amlmod.h>
#include <android/log.h>
#include <ctime>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include "isautils.h"

MYMOD(net.custom.mapteleport, MapTeleport, 1.1, Custom)
NEEDGAME(com.rockstargames.gtasa)
BEGIN_DEPLIST()
    ADD_DEPENDENCY(net.rusjj.gtasa.utils)
END_DEPLIST()

struct CVector { float x, y, z; };

static ISAUtils* sautils = nullptr;
static void* hGTASA = nullptr;

static bool* m_UserPause = nullptr;
static bool* m_CodePause = nullptr;
static float (*FindGroundZForCoord)(float x, float y) = nullptr;
static void (*RequestCollision)(const CVector& pos, int areaCode) = nullptr;
static void (*LoadAllRequestedModels)(bool onlyQuickRequests) = nullptr;

DEFOPCODE(01F5, GET_PLAYER_CHAR, iv);
DEFOPCODE(00DF, IS_CHAR_IN_ANY_CAR, i);
DEFOPCODE(03C0, GET_CAR_CHAR_IS_USING, iv);
DEFOPCODE(00AB, SET_CAR_COORDINATES, ifff);
DEFOPCODE(00A1, SET_CHAR_COORDINATES, ifff);
DEFOPCODE(03CB, SET_RENDERING_ORIGIN, fff);
DEFOPCODE(04E4, REFRESH_RENDERER, ff);
DEFOPCODE(0373, RESTORE_CAMERA_JUMPCUT, );
DEFOPCODE(018C, PLAY_SOUND, fffi);

static int g_LastBlipHandle = 0;
static CVector g_LastTargetPos = {0.0f, 0.0f, 0.0f};
static uint64_t g_LastBlipTimeMs = 0;
static uint64_t g_LastClearTimeMs = 0;
static bool g_bPendingTeleport = false;
static CVector g_TeleportPos = {0.0f, 0.0f, 0.0f};

static void LogMsg(const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    __android_log_print(ANDROID_LOG_INFO, "MapTeleport", "%s", buf);
    FILE* f = fopen("/sdcard/Android/data/com.rockstargames.gtasa/files/maptp_log.txt", "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
}

static uint64_t GetTimeMs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void DoTeleport(const CVector& targetPos)
{
    if (!sautils || !FindGroundZForCoord) return;
    int pedHandle = 0;
    CALLSCM(GET_PLAYER_CHAR, 0, &pedHandle);
    if (pedHandle <= 0) return;

    CVector pos = targetPos;
    pos.z = 950.0f;
    CALLSCM(SET_RENDERING_ORIGIN, pos.x, pos.y, pos.z);
    CALLSCM(REFRESH_RENDERER, pos.x, pos.y);
    if (RequestCollision) RequestCollision(pos, 0);
    if (LoadAllRequestedModels) LoadAllRequestedModels(false);

    float groundZ = FindGroundZForCoord(pos.x, pos.y);
    pos.z = (groundZ > -50.0f) ? (groundZ + 1.5f) : 50.0f;

    if (CALLSCM(IS_CHAR_IN_ANY_CAR, pedHandle))
    {
        int carHandle = 0;
        CALLSCM(GET_CAR_CHAR_IS_USING, pedHandle, &carHandle);
        if (carHandle > 0) CALLSCM(SET_CAR_COORDINATES, carHandle, pos.x, pos.y, pos.z);
        else CALLSCM(SET_CHAR_COORDINATES, pedHandle, pos.x, pos.y, pos.z);
    }
    else
    {
        CALLSCM(SET_CHAR_COORDINATES, pedHandle, pos.x, pos.y, pos.z);
    }
    CALLSCM(RESTORE_CAMERA_JUMPCUT);
    CALLSCM(PLAY_SOUND, 0.0f, 0.0f, 0.0f, 1058);
    LogMsg("Teleported to (%.2f, %.2f, %.2f)", pos.x, pos.y, pos.z);
}

DECL_HOOK(int, SetCoordBlip, int type, CVector posn, unsigned int color, int display, char* scriptName)
{
    int handle = SetCoordBlip(type, posn, color, display, scriptName);
    uint64_t now = GetTimeMs();
    LogMsg("SetCoordBlip type=%d handle=%d pos=(%.1f, %.1f)", type, handle, posn.x, posn.y);
    if (handle != 0 && type == 4)
    {
        g_LastBlipHandle = handle;
        g_LastTargetPos = posn;
        g_LastBlipTimeMs = now;
        if (now - g_LastClearTimeMs < 600)
        {
            g_bPendingTeleport = true;
            g_TeleportPos = posn;
            LogMsg("Queued TP (clear->place)");
        }
    }
    return handle;
}

DECL_HOOKv(ClearBlip, int blipIdx)
{
    uint64_t now = GetTimeMs();
    if (blipIdx != 0 && blipIdx == g_LastBlipHandle)
    {
        LogMsg("ClearBlip handle=%d", blipIdx);
        if (now - g_LastBlipTimeMs < 600)
        {
            g_bPendingTeleport = true;
            g_TeleportPos = g_LastTargetPos;
            LogMsg("Queued TP (place->clear)");
        }
        g_LastClearTimeMs = now;
    }
    ClearBlip(blipIdx);
}

DECL_HOOKv(DrawRadarOverlay, bool bFullMap)
{
    DrawRadarOverlay(bFullMap);
    if (!bFullMap && g_bPendingTeleport)
    {
        g_bPendingTeleport = false;
        DoTeleport(g_TeleportPos);
    }
}

extern "C" void OnModLoad()
{
    FILE* f = fopen("/sdcard/Android/data/com.rockstargames.gtasa/files/maptp_log.txt", "w");
    if (f) { fprintf(f, "MapTeleport v1.1 init\n"); fclose(f); }

    sautils = (ISAUtils*)GetInterface("SAUtils");
    hGTASA = aml->GetLibHandle("libGTASA.so");
    LogMsg("sautils=%p hGTASA=%p", sautils, hGTASA);
    if (!sautils || !hGTASA) return;

    SET_TO(m_UserPause, aml->GetSym(hGTASA, "_ZN6CTimer11m_UserPauseE"));
    SET_TO(m_CodePause, aml->GetSym(hGTASA, "_ZN6CTimer11m_CodePauseE"));
    SET_TO(FindGroundZForCoord, aml->GetSym(hGTASA, "_ZN6CWorld19FindGroundZForCoordEff"));
    SET_TO(RequestCollision, aml->GetSym(hGTASA, "_ZN9CColStore16RequestCollisionERK7CVectori"));
    SET_TO(LoadAllRequestedModels, aml->GetSym(hGTASA, "_ZN10CStreaming22LoadAllRequestedModelsEb"));

    void* pSetCoordBlip = aml->GetSym(hGTASA, "_ZN6CRadar12SetCoordBlipE9eBlipType7CVectorj12eBlipDisplayPc");
    if (!pSetCoordBlip) pSetCoordBlip = aml->GetSym(hGTASA, "_ZN6CRadar12SetCoordBlipE9eBlipType7CVectorj12eBlipDisplayPKc");
    void* pClearBlip = aml->GetSym(hGTASA, "_ZN6CRadar9ClearBlipEi");
    void* pOverlay = aml->GetSym(hGTASA, "_ZN6CRadar20DrawRadarGangOverlayEb");

    LogMsg("syms: SetCoord=%p Clear=%p Overlay=%p GroundZ=%p", pSetCoordBlip, pClearBlip, pOverlay, FindGroundZForCoord);

    if (pSetCoordBlip) HOOK(SetCoordBlip, pSetCoordBlip);
    if (pClearBlip) HOOK(ClearBlip, pClearBlip);
    if (pOverlay) HOOK(DrawRadarOverlay, pOverlay);
}
