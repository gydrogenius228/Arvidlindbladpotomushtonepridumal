#include <mod/amlmod.h>
#include <mod/logger.h>
#include <ctime>
#include <cstdint>
#include "isautils.h"

MYMOD(net.custom.mapteleport, MapTeleport, 1.0, Custom)
NEEDGAME(com.rockstargames.gtasa)
BEGIN_DEPLIST()
    ADD_DEPENDENCY(net.rusjj.gtasa.utils)
END_DEPLIST()

struct CVector
{
    float x, y, z;
};

static ISAUtils* sautils = nullptr;
static uintptr_t pGTASA = 0;
static void* hGTASA = nullptr;

static bool* m_UserPause = nullptr;
static float (*FindGroundZForCoord)(float x, float y) = nullptr;
static void (*RequestCollision)(const CVector& pos, int areaCode) = nullptr;
static void (*LoadAllRequestedModels)(bool onlyQuickRequests) = nullptr;

// Vanilla GTA SA script opcodes (works identically on 32-bit and 64-bit)
DEFOPCODE(01F5, GET_PLAYER_CHAR, iv);        // 01F5: ped = get_player_char 0
DEFOPCODE(00DF, IS_CHAR_IN_ANY_CAR, i);      // 00DF: actor ped driving
DEFOPCODE(03C0, GET_CAR_CHAR_IS_USING, iv);  // 03C0: car = actor ped car
DEFOPCODE(00AB, SET_CAR_COORDINATES, ifff);  // 00AB: put_car car at x y z
DEFOPCODE(00A1, SET_CHAR_COORDINATES, ifff); // 00A1: put_actor ped at x y z
DEFOPCODE(03CB, SET_RENDERING_ORIGIN, fff);  // 03CB: set_rendering_origin_at x y z
DEFOPCODE(04E4, REFRESH_RENDERER, ff);       // 04E4: refresh_game_renderer_at x y
DEFOPCODE(0373, RESTORE_CAMERA_JUMPCUT, );   // 0373: set_camera_directly_behind_player
DEFOPCODE(018C, PLAY_SOUND, fffi);           // 018C: play_sound 1058 at 0 0 0

// Double-tap tracking state
static int g_LastBlipHandle = 0;
static CVector g_LastTargetPos = {0.0f, 0.0f, 0.0f};
static uint64_t g_LastBlipTimeMs = 0;
static uint64_t g_LastClearTimeMs = 0;

static bool g_bPendingTeleport = false;
static CVector g_TeleportPos = {0.0f, 0.0f, 0.0f};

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
        if (carHandle > 0)
        {
            CALLSCM(SET_CAR_COORDINATES, carHandle, pos.x, pos.y, pos.z);
        }
        else
        {
            CALLSCM(SET_CHAR_COORDINATES, pedHandle, pos.x, pos.y, pos.z);
        }
    }
    else
    {
        CALLSCM(SET_CHAR_COORDINATES, pedHandle, pos.x, pos.y, pos.z);
    }

    CALLSCM(RESTORE_CAMERA_JUMPCUT);
    CALLSCM(PLAY_SOUND, 0.0f, 0.0f, 0.0f, 1058);
    logger->Info("Teleported to (%.2f, %.2f, %.2f)", pos.x, pos.y, pos.z);
}

DECL_HOOK(int, SetCoordBlip, int type, CVector posn, unsigned int color, int display, char* scriptName)
{
    int handle = SetCoordBlip(type, posn, color, display, scriptName);

    if (m_UserPause && *m_UserPause && handle != 0)
    {
        uint64_t now = GetTimeMs();
        g_LastBlipHandle = handle;
        g_LastTargetPos = posn;
        g_LastBlipTimeMs = now;

        if (now - g_LastClearTimeMs < 550)
        {
            g_bPendingTeleport = true;
            g_TeleportPos = posn;
            logger->Info("Double-tap (clear->place) queued teleport to (%.2f, %.2f)", posn.x, posn.y);
        }
    }
    return handle;
}

DECL_HOOKv(ClearBlip, int blipIdx)
{
    if (m_UserPause && *m_UserPause && blipIdx != 0)
    {
        uint64_t now = GetTimeMs();
        if (blipIdx == g_LastBlipHandle)
        {
            if (now - g_LastBlipTimeMs < 550)
            {
                g_bPendingTeleport = true;
                g_TeleportPos = g_LastTargetPos;
                logger->Info("Double-tap (place->clear) queued teleport to (%.2f, %.2f)", g_TeleportPos.x, g_TeleportPos.y);
            }
            g_LastClearTimeMs = now;
        }
    }
    ClearBlip(blipIdx);
}

DECL_HOOKv(PreRenderEnd)
{
    PreRenderEnd();

    if (m_UserPause && !(*m_UserPause) && g_bPendingTeleport)
    {
        g_bPendingTeleport = false;
        DoTeleport(g_TeleportPos);
    }
}

extern "C" void OnModLoad()
{
    logger->SetTag("MapTeleport");

    sautils = (ISAUtils*)GetInterface("SAUtils");
    if (!sautils)
    {
        logger->Error("SAUtils interface not found!");
        return;
    }

    pGTASA = aml->GetLib("libGTASA.so");
    hGTASA = aml->GetLibHandle("libGTASA.so");
    if (!pGTASA || !hGTASA)
    {
        logger->Error("Failed to find libGTASA.so!");
        return;
    }

    SET_TO(m_UserPause, aml->GetSym(hGTASA, "_ZN6CTimer11m_UserPauseE"));
    SET_TO(FindGroundZForCoord, aml->GetSym(hGTASA, "_ZN6CWorld19FindGroundZForCoordEff"));
    SET_TO(RequestCollision, aml->GetSym(hGTASA, "_ZN9CColStore16RequestCollisionERK7CVectori"));
    SET_TO(LoadAllRequestedModels, aml->GetSym(hGTASA, "_ZN10CStreaming22LoadAllRequestedModelsEb"));

    HOOK(SetCoordBlip, aml->GetSym(hGTASA, "_ZN6CRadar12SetCoordBlipE9eBlipType7CVectorj12eBlipDisplayPc"));
    HOOK(ClearBlip, aml->GetSym(hGTASA, "_ZN6CRadar9ClearBlipEi"));
    HOOKPLT(PreRenderEnd, pGTASA + BYBIT(0x6737EC, 0x845EC8));

    logger->Info("MapTeleport loaded successfully!");
}
