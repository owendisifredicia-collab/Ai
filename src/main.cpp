#include <mod/amlmod.h>
#include <mod/iaml.h>
#include <mod/logger.h>

#include <aml-psdk/game_sa/Events.h>
#include <aml-psdk/game_sa/base/Timer.h>
#include <aml-psdk/game_sa/other/Clock.h>
#include <aml-psdk/game_sa/engine/World.h>
#include <aml-psdk/game_sa/entity/Entity.h>
#include <aml-psdk/game_sa/entity/Ped.h>
#include <aml-psdk/game_sa/entity/PlayerPed.h>
#include <aml-psdk/game_sa/other/Pools.h>
#include <aml-psdk/game_sa/enum/PedEnums.h>
#include <aml-psdk/game_sa/utils/OpcodeCaller.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

MYMOD(net.owendisifredicia.salivingworld, SA Living World, 0.1.0, Owen)

namespace {
constexpr int kEntityCapacity = 64;
constexpr int kStateCapacity = 48;

struct Config {
    bool enabled = true;
    bool fileLogging = true;
    int maxManagedPeds = 18;
    int searchRadius = 42;
    int entityCapacity = 64;
    unsigned int scanIntervalMs = 2500;
    unsigned int activityDurationMs = 26000;
    int chatChance = 30;
    int sitChance = 18;
} g_cfg;

struct PedState {
    int ref = -1;
    unsigned int expiresAt = 0;
    bool active = false;
};

PedState g_states[kStateCapacity]{};
unsigned int g_nextScan = 0;
unsigned int g_nextConfigCheck = 0;
char g_configPath[512]{};
char g_logPath[512]{};

void Log(const char* message) {
    if (!g_cfg.fileLogging || !g_logPath[0]) return;
    FILE* f = std::fopen(g_logPath, "a");
    if (!f) return;
    std::fprintf(f, "[%u] %s\n", CTimer::GetTimeMS(), message);
    std::fclose(f);
}

char* Trim(char* s) {
    while (*s && std::isspace(static_cast<unsigned char>(*s))) ++s;
    char* end = s + std::strlen(s);
    while (end > s && std::isspace(static_cast<unsigned char>(end[-1]))) --end;
    *end = '\0';
    return s;
}

void LoadConfig() {
    if (!aml) return;
    const char* base = aml->GetAndroidDataPath();
    if (!base || !*base) return;

    char dir[512]{};
    std::snprintf(dir, sizeof(dir), "%s/ModConfigs", base);
    mkdir(dir, 0775);
    std::snprintf(g_configPath, sizeof(g_configPath), "%s/SA_Living_World.ini", dir);
    std::snprintf(g_logPath, sizeof(g_logPath), "%s/SA_Living_World.log", dir);

    FILE* f = std::fopen(g_configPath, "r");
    if (!f) {
        f = std::fopen(g_configPath, "w");
        if (f) {
            std::fprintf(f,
                "[SA_Living_World]\nEnabled=1\nMaxManagedPeds=18\nSearchRadius=42.0\n"
                "ScanIntervalMs=2500\nActivityDurationMs=26000\nChatChance=30\n"
                "SitChance=18\nEntityCapacity=64\nFileLogging=1\n");
            std::fclose(f);
        }
        Log("Created default INI.");
        return;
    }

    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        char* p = Trim(line);
        if (!*p || *p == ';' || *p == '#' || *p == '[') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq++ = '\0';
        char* key = Trim(p);
        char* value = Trim(eq);
        if (!std::strcmp(key, "Enabled")) g_cfg.enabled = std::atoi(value) != 0;
        else if (!std::strcmp(key, "FileLogging")) g_cfg.fileLogging = std::atoi(value) != 0;
        else if (!std::strcmp(key, "MaxManagedPeds")) g_cfg.maxManagedPeds = std::clamp(std::atoi(value), 1, 36);
        else if (!std::strcmp(key, "SearchRadius")) g_cfg.searchRadius = std::clamp(static_cast<int>(std::atof(value)), 12, 90);
        else if (!std::strcmp(key, "ScanIntervalMs")) g_cfg.scanIntervalMs = std::clamp(std::atoi(value), 800, 10000);
        else if (!std::strcmp(key, "ActivityDurationMs")) g_cfg.activityDurationMs = std::clamp(std::atoi(value), 8000, 120000);
        else if (!std::strcmp(key, "ChatChance")) g_cfg.chatChance = std::clamp(std::atoi(value), 0, 100);
        else if (!std::strcmp(key, "SitChance")) g_cfg.sitChance = std::clamp(std::atoi(value), 0, 100);
        else if (!std::strcmp(key, "EntityCapacity")) g_cfg.entityCapacity = std::clamp(std::atoi(value), 16, kEntityCapacity);
    }
    std::fclose(f);
}

PedState* FindState(int ref) {
    for (auto& s : g_states) if (s.active && s.ref == ref) return &s;
    return nullptr;
}

PedState* AllocateState() {
    for (auto& s : g_states) if (!s.active) return &s;
    return nullptr;
}

bool IsEligible(CPed* ped, CPlayerPed* player) {
    return ped && player && ped != player && ped->IsAlive() && !ped->IsPlayer() &&
           !ped->bInVehicle && !ped->bFallenDown && ped->IsPedInControl();
}

CEntity* FindSeatAttractor(CPed* ped, C2dEffect*& effect) {
    CEntity* entities[kEntityCapacity]{};
    i16 found = 0;
    CWorld::FindObjectsInRange(ped->GetPosition(), 3.0f, true, &found,
        g_cfg.entityCapacity, entities, true, false, false, true, false);

    for (i16 i = 0; i < found && i < g_cfg.entityCapacity; ++i) {
        CEntity* entity = entities[i];
        if (!entity || (!entity->IsObject() && !entity->IsBuilding())) continue;
        C2dEffect* candidate = entity->GetRandom2dEffect(EFFECT_ATTRACTOR, 1);
        if (!candidate) continue;
        const unsigned char type = candidate->pedAttractor.m_nAttractorType;
        if (type != PED_ATTRACTOR_SEAT && type != PED_ATTRACTOR_STEP &&
            type != PED_ATTRACTOR_PARK) continue;
        effect = candidate;
        return entity;
    }
    effect = nullptr;
    return nullptr;
}

int FindChatPartner(CPed* ped, CPlayerPed* player) {
    CEntity* entities[kEntityCapacity]{};
    i16 found = 0;
    CWorld::FindObjectsInRange(ped->GetPosition(), 7.5f, true, &found,
        g_cfg.entityCapacity, entities, false, false, true, false, false);
    for (i16 i = 0; i < found && i < g_cfg.entityCapacity; ++i) {
        CEntity* entity = entities[i];
        if (!entity || !entity->IsPed()) continue;
        CPed* other = entity->AsPed();
        if (!IsEligible(other, player) || other == ped) continue;
        const int ref = CPools::GetPedRef(other);
        if (ref >= 0 && !FindState(ref)) return ref;
    }
    return -1;
}

bool StartSit(CPed* ped, int ref) {
    C2dEffect* effect = nullptr;
    CEntity* seat = FindSeatAttractor(ped, effect);
    if (!seat || !effect) return false;

    char attractorName[9]{};
    std::memcpy(attractorName, effect->pedAttractor.m_szScriptName, 8);
    const CVector pos = seat->GetPosition();
    return Command<TASK_USE_CLOSEST_MAP_ATTRACTOR>(
        ref, 3.0f, static_cast<int>(seat->m_nModelIndex),
        pos.x, pos.y, pos.z, attractorName);
}

void Register(PedState* slot, int ref, unsigned int now) {
    if (!slot) return;
    slot->ref = ref;
    slot->expiresAt = now + g_cfg.activityDurationMs;
    slot->active = true;
}

void PruneStates(unsigned int now) {
    for (auto& s : g_states) {
        if (!s.active) continue;
        CPed* ped = CPools::GetPed(s.ref);
        if (!ped || !ped->IsAlive() || static_cast<int>(now - s.expiresAt) >= 0)
            s = {};
    }
}

void ProcessAmbient(CPlayerPed* player, unsigned int now) {
    PruneStates(now);
    CEntity* entities[kEntityCapacity]{};
    i16 found = 0;
    CWorld::FindObjectsInRange(player->GetPosition(), static_cast<float>(g_cfg.searchRadius),
        true, &found, g_cfg.entityCapacity, entities, false, false, true, false, false);

    int managed = 0;
    for (const auto& s : g_states) if (s.active) ++managed;
    int changed = 0;

    const int hour = CClock::ms_nGameClockHours;
    const bool socialHours = hour >= 10 && hour <= 21;
    const int chatChance = socialHours ? g_cfg.chatChance : g_cfg.chatChance / 2;
    const int sitChance = (hour >= 8 && hour <= 20) ? g_cfg.sitChance : g_cfg.sitChance / 2;

    for (i16 i = 0; i < found && i < g_cfg.entityCapacity; ++i) {
        if (managed >= g_cfg.maxManagedPeds || changed >= 2) break;
        CEntity* entity = entities[i];
        if (!entity || !entity->IsPed()) continue;
        CPed* ped = entity->AsPed();
        if (!IsEligible(ped, player)) continue;

        const int ref = CPools::GetPedRef(ped);
        if (ref < 0 || FindState(ref)) continue;
        PedState* slot = AllocateState();
        if (!slot) break;

        // Reserve this state before assigning a partner, so both peds receive
        // distinct handles and cannot overwrite one another in the state table.
        slot->ref = ref;
        slot->expiresAt = now + g_cfg.activityDurationMs;
        slot->active = true;

        bool assigned = false;
        const int roll = std::rand() % 100;
        if (roll < chatChance) {
            const int partnerRef = FindChatPartner(ped, player);
            CPed* partner = partnerRef >= 0 ? CPools::GetPed(partnerRef) : nullptr;
            if (partner && IsEligible(partner, player)) {
                PedState* partnerSlot = AllocateState();
                if (partnerSlot) {
                    Command<TASK_CHAT_WITH_CHAR>(ref, partnerRef, 1, 1);
                    Command<TASK_CHAT_WITH_CHAR>(partnerRef, ref, 1, 1);
                    Register(partnerSlot, partnerRef, now);
                    assigned = true;
                }
            }
        }
        if (!assigned && roll < chatChance + sitChance)
            assigned = StartSit(ped, ref);

        if (!assigned)
            assigned = Command<TASK_WANDER_STANDARD>(ref);

        if (assigned) {
            slot->expiresAt = now + g_cfg.activityDurationMs;
            ++managed;
            ++changed;
        } else {
            *slot = {};
        }
    }
}

void GameProcess() {
    const unsigned int now = CTimer::GetTimeMS();
    if (static_cast<int>(now - g_nextConfigCheck) >= 0) {
        g_nextConfigCheck = now + 4000;
        LoadConfig();
    }
    if (!g_cfg.enabled || static_cast<int>(now - g_nextScan) < 0) return;
    g_nextScan = now + g_cfg.scanIntervalMs;

    CPlayerPed* player = FindPlayerPed(-1);
    if (!player || !player->IsAlive() || player->bInVehicle) return;
    ProcessAmbient(player, now);
}
}

ON_MOD_LOAD() {
    logger->SetTag("SA Living World");
    LoadConfig();
    Log("Plugin loaded.");
    Events::gameProcessEvent += []() { GameProcess(); };
}
