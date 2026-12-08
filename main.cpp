#include <mod/amlmod.h>
#include <mod/logger.h>
#include <ctime>

#ifdef AML32
    #include "GTASA_STRUCTS.h"
#else
    #include "GTASA_STRUCTS_210.h"
#endif

MYMOD(net.custom.mapteleport, MapTeleport, 1.0, Custom)
NEEDGAME(com.rockstargames.gtasa)

static uintptr_t pGTASA = 0;
static void* hGTASA = nullptr;

// Game pointers & functions
static MobileMenu* gMobileMenu = nullptr;
static tRadarTrace* pRadarTrace = nullptr;
static bool* m_UserPause = nullptr;

static CPed* (*FindPlayerPed)(int playerId) = nullptr;
static CVehicle* (*FindPlayerVehicle)(int playerId, bool includeRemote) = nullptr;
static float (*FindGroundZForCoord)(float x, float y) = nullptr;
static void (*RequestCollision)(const CVector& pos, int areaCode) = nullptr;
static void (*LoadAllRequestedModels)(bool onlyQuickRequests) = nullptr;

// Double-tap tracking state
static int g_LastBlipIdx = 0;
static CVector g_LastTargetPos(0.0f, 0.0f, 0.0f);
static uint64_t g_LastBlipTimeMs = 0;
static uint64_t g_LastClearTimeMs = 0;

static bool g_bPendingTeleport = false;
static CVector g_TeleportPos(0.0f, 0.0f, 0.0f);

static uint64_t GetTimeMs()
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void DoTeleport(const CVector& targetPos)
{
    if (!FindPlayerPed || !FindGroundZForCoord) return;

    CVector pos = targetPos;
    pos.z = 950.0f;

    if (RequestCollision)
    {
        RequestCollision(pos, 0);
    }
    if (LoadAllRequestedModels)
    {
        LoadAllRequestedModels(false);
    }

    float groundZ = FindGroundZForCoord(pos.x, pos.y);
    pos.z = (groundZ > -50.0f) ? (groundZ + 1.5f) : 50.0f;

    CVehicle* veh = FindPlayerVehicle ? FindPlayerVehicle(-1, false) : nullptr;
    if (veh)
    {
        veh->Teleport(pos, false);
        logger->Info("Teleported vehicle to (%.2f, %.2f, %.2f)", pos.x, pos.y, pos.z);
    }
    else
    {
        CPed* ped = FindPlayerPed(-1);
        if (ped)
        {
            ped->Teleport(pos, false);
            logger->Info("Teleported player to (%.2f, %.2f, %.2f)", pos.x, pos.y, pos.z);
        }
    }
}

DECL_HOOKv(ClearBlip, int blipIdx)
{
    if (m_UserPause && *m_UserPause && blipIdx != 0)
    {
        uint64_t now = GetTimeMs();
        if ((blipIdx & 0xFFFF) == (g_LastBlipIdx & 0xFFFF))
        {
            if (now - g_LastBlipTimeMs < 550)
            {
                g_bPendingTeleport = true;
                g_TeleportPos = g_LastTargetPos;
                logger->Info("Double-tap detected (place->clear): queued teleport to (%.2f, %.2f)", g_TeleportPos.x, g_TeleportPos.y);
            }
            g_LastClearTimeMs = now;
        }
    }
    ClearBlip(blipIdx);
}

DECL_HOOKv(PreRenderEnd)
{
    PreRenderEnd();

    if (!m_UserPause || !gMobileMenu || !pRadarTrace) return;

    if (*m_UserPause)
    {
        int blipIdx = gMobileMenu->m_nTargetBlipIndex;
        if (blipIdx != 0 && blipIdx != g_LastBlipIdx)
        {
            uint64_t now = GetTimeMs();
            g_LastBlipIdx = blipIdx;
            g_LastTargetPos = pRadarTrace[blipIdx & 0xFFFF].m_vecPos;
            g_LastBlipTimeMs = now;

            if (now - g_LastClearTimeMs < 550)
            {
                g_bPendingTeleport = true;
                g_TeleportPos = g_LastTargetPos;
                logger->Info("Double-tap detected (clear->place): queued teleport to (%.2f, %.2f)", g_TeleportPos.x, g_TeleportPos.y);
            }
        }
        else if (blipIdx == 0)
        {
            g_LastBlipIdx = 0;
        }
    }
    else if (g_bPendingTeleport)
    {
        g_bPendingTeleport = false;
        DoTeleport(g_TeleportPos);
    }
}

extern "C" void OnModLoad()
{
    logger->SetTag("MapTeleport");

    pGTASA = aml->GetLib("libGTASA.so");
    hGTASA = aml->GetLibHandle("libGTASA.so");
    if (!pGTASA || !hGTASA)
    {
        logger->Error("Failed to find libGTASA.so!");
        return;
    }

    SET_TO(gMobileMenu, aml->GetSym(hGTASA, "gMobileMenu"));
    SET_TO(pRadarTrace, aml->GetSym(hGTASA, "_ZN6CRadar13ms_RadarTraceE"));
    SET_TO(m_UserPause, aml->GetSym(hGTASA, "_ZN6CTimer11m_UserPauseE"));

    SET_TO(FindPlayerPed, aml->GetSym(hGTASA, "_Z13FindPlayerPedi"));
    SET_TO(FindPlayerVehicle, aml->GetSym(hGTASA, "_Z17FindPlayerVehicleib"));
    SET_TO(FindGroundZForCoord, aml->GetSym(hGTASA, "_ZN6CWorld19FindGroundZForCoordEff"));
    SET_TO(RequestCollision, aml->GetSym(hGTASA, "_ZN9CColStore16RequestCollisionERK7CVectori"));
    SET_TO(LoadAllRequestedModels, aml->GetSym(hGTASA, "_ZN10CStreaming22LoadAllRequestedModelsEb"));

    HOOK(ClearBlip, aml->GetSym(hGTASA, "_ZN6CRadar9ClearBlipEi"));
    HOOKPLT(PreRenderEnd, pGTASA + BYBIT(0x6737EC, 0x845EC8));

    logger->Info("MapTeleport loaded successfully!");
}
