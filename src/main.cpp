#include <mod/amlmod.h>
#include <mod/iaml.h>
#include <mod/logger.h>

#include <aml-psdk/game_sa/Events.h>
#include <aml-psdk/game_sa/base/Timer.h>
#include <aml-psdk/game_sa/other/Clock.h>
#include <aml-psdk/game_sa/engine/World.h>
#include <aml-psdk/game_sa/engine/2dEffect.h>
#include <aml-psdk/game_sa/entity/Entity.h>
#include <aml-psdk/game_sa/entity/Ped.h>
#include <aml-psdk/game_sa/entity/PlayerPed.h>
#include <aml-psdk/game_sa/ai/PedIntelligence.h>
#include <aml-psdk/game_sa/ai/TaskManager.h>
#include <aml-psdk/game_sa/ai/tasks/Task.h>
#include <aml-psdk/game_sa/enum/TaskType.h>
#include <aml-psdk/game_sa/other/Pools.h>
#include <aml-psdk/game_sa/other/Population.h>
#include <aml-psdk/game_sa/utils/OpcodeCaller.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <sys/stat.h>

MYMOD(net.owendisifredicia.salivingworld, SA Living World, 0.2.0, Owen)

namespace {
constexpr int kEntityCapacity = 64;
constexpr int kStateCapacity = 48;

struct Config {
    bool enabled = true;
    bool fileLogging = true;
    int maxManagedPeds = 18;
    int searchRadius = 42;
    int entityCapacity = 64;
    int maxNewActivitiesPerScan = 2;
    int chatChance = 28;
    int attractorChance = 36;
    float pedDensityMultiplier = 1.10f;
    unsigned int scanIntervalMs = 2500;
    unsigned int activityDurationMs = 26000;
} g_cfg;

struct PedState {
    int ref = -1;
    unsigned int expiresAt = 0;
    bool active = false;
};

PedState g_states[kStateCapacity]{};
unsigned int g_nextScan = 0;
unsigned int g_nextConfigCheck = 0;
char g_logPath[512]{};
float g_originalPedDensity = 1.0f;
float g_appliedPedDensity = -1.0f;
bool g_densityCaptured = false;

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

void ApplyPedDensity() {
    if (!g_densityCaptured) {
        g_originalPedDensity = CPopulation::PedDensityMultiplier;
        g_densityCaptured = true;
    }
    const float desired = g_cfg.enabled ? g_cfg.pedDensityMultiplier : g_originalPedDensity;
    if (std::fabs(desired - g_appliedPedDensity) > 0.001f) {
        CPopulation::PedDensityMultiplier = desired;
        g_appliedPedDensity = desired;
        Log("Applied pedestrian population density setting.");
    }
}

void LoadConfig() {
    if (!aml) return;
    const char* base = aml->GetAndroidDataPath();
    if (!base || !*base) return;

    char dir[512]{};
    char configPath[512]{};
    std::snprintf(dir, sizeof(dir), "%s/ModConfigs", base);
    mkdir(dir, 0775);
    std::snprintf(configPath, sizeof(configPath), "%s/SA_Living_World.ini", dir);
    std::snprintf(g_logPath, sizeof(g_logPath), "%s/SA_Living_World.log", dir);

    FILE* f = std::fopen(configPath, "r");
    if (!f) {
        f = std::fopen(configPath, "w");
        if (!f) {
            Log("ERROR: unable to create default INI.");
            return;
        }
        std::fprintf(f,
            "[SA_Living_World]\nEnabled=1\nMaxManagedPeds=18\nSearchRadius=42\n"
            "ScanIntervalMs=2500\nActivityDurationMs=26000\nChatChance=28\n"
            "AttractorChance=36\nPedDensityMultiplier=1.10\nMaxNewActivitiesPerScan=2\nEntityCapacity=64\nFileLogging=1\n");
        std::fclose(f);
        ApplyPedDensity();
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
        else if (!std::strcmp(key, "SearchRadius")) g_cfg.searchRadius = std::clamp(std::atoi(value), 12, 90);
        else if (!std::strcmp(key, "ScanIntervalMs")) g_cfg.scanIntervalMs = std::clamp(std::atoi(value), 800, 10000);
        else if (!std::strcmp(key, "ActivityDurationMs")) g_cfg.activityDurationMs = std::clamp(std::atoi(value), 8000, 120000);
        else if (!std::strcmp(key, "ChatChance")) g_cfg.chatChance = std::clamp(std::atoi(value), 0, 100);
        else if (!std::strcmp(key, "AttractorChance")) g_cfg.attractorChance = std::clamp(std::atoi(value), 0, 100);
        else if (!std::strcmp(key, "PedDensityMultiplier")) g_cfg.pedDensityMultiplier = std::clamp(static_cast<float>(std::atof(value)), 0.70f, 1.20f);
        else if (!std::strcmp(key, "MaxNewActivitiesPerScan")) g_cfg.maxNewActivitiesPerScan = std::clamp(std::atoi(value), 1, 4);
        else if (!std::strcmp(key, "EntityCapacity")) g_cfg.entityCapacity = std::clamp(std::atoi(value), 16, kEntityCapacity);
    }
    std::fclose(f);
    ApplyPedDensity();
}

PedState* FindState(int ref) {
    for (auto& state : g_states)
        if (state.active && state.ref == ref) return &state;
    return nullptr;
}

PedState* AllocateState() {
    for (auto& state : g_states)
        if (!state.active) return &state;
    return nullptr;
}

bool IsIdleForAmbient(CPed* ped) {
    if (!ped || !ped->m_pIntelligence) return false;
    CTask* task = ped->m_pIntelligence->m_TaskMgr.GetActiveTask();
    if (!task) return true;
    const eTaskType type = task->GetTaskType();
    // Only take over peds that are genuinely idle. Existing combat, flee,
    // mission, police, traffic, scripted and native wander tasks are untouched.
    return type == TASK_SIMPLE_STAND_STILL || type == TASK_SIMPLE_PAUSE;
}

bool IsEligible(CPed* ped, CPlayerPed* player) {
    return ped && player && ped != player && ped->IsAlive() && !ped->IsPlayer() &&
           !ped->bInVehicle && !ped->bFallenDown && ped->IsPedInControl() &&
           !ped->bHasAScriptBrain && !ped->bWaitingForScriptBrainToLoad &&
           !ped->bHasGroupDriveTask && !ped->bIsBeingArrested &&
           ped->m_nPedType < PED_TYPE_MISSION1 &&
           !FindState(CPools::GetPedRef(ped)) && IsIdleForAmbient(ped);
}

CEntity* FindMapAttractor(CPed* ped, C2dEffect*& effect, int hour) {
    CEntity* entities[kEntityCapacity]{};
    i16 found = 0;
    CWorld::FindObjectsInRange(ped->GetPosition(), 4.0f, true, &found,
        g_cfg.entityCapacity, entities, true, false, false, true, false);

    for (i16 i = 0; i < found && i < g_cfg.entityCapacity; ++i) {
        CEntity* entity = entities[i];
        if (!entity || (!entity->IsObject() && !entity->IsBuilding())) continue;
        C2dEffect* candidate = entity->GetRandom2dEffect(EFFECT_ATTRACTOR, 1);
        if (!candidate) continue;

        const unsigned char type = candidate->pedAttractor.m_nAttractorType;
        bool usable = false;
        switch (type) {
            case PED_ATTRACTOR_ATM:
                usable = hour >= 7 && hour <= 22; // native ATM interaction
                break;
            case PED_ATTRACTOR_SEAT:
            case PED_ATTRACTOR_STEP:
                usable = hour >= 6 && hour <= 23; // sit/rest
                break;
            case PED_ATTRACTOR_STOP:
            case PED_ATTRACTOR_PIZZA:
            case PED_ATTRACTOR_LOOK_AT:
                usable = hour >= 8 && hour <= 22; // queue, pause, browse
                break;
            case PED_ATTRACTOR_SHELTER:
                usable = true; // native game task handles weather behaviour
                break;
            case PED_ATTRACTOR_PARK:
                usable = hour >= 6 && hour < 18; // daytime resting
                break;
            default:
                usable = false; // never launch scripted/unknown attractors
                break;
        }
        if (!usable) continue;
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
        if (other == ped || !IsEligible(other, player)) continue;
        const int ref = CPools::GetPedRef(other);
        if (ref >= 0) return ref;
    }
    return -1;
}

bool StartAttractor(CPed* ped, int ref, int hour) {
    C2dEffect* effect = nullptr;
    CEntity* target = FindMapAttractor(ped, effect, hour);
    if (!target || !effect) return false;

    char attractorName[9]{};
    std::memcpy(attractorName, effect->pedAttractor.m_szScriptName, 8);
    const CVector pos = target->GetPosition();
    return Command<TASK_USE_CLOSEST_MAP_ATTRACTOR>(
        ref, 4.0f, static_cast<int>(target->m_nModelIndex),
        pos.x, pos.y, pos.z, attractorName);
}

void Register(PedState* slot, int ref, unsigned int now) {
    if (!slot) return;
    slot->ref = ref;
    slot->expiresAt = now + g_cfg.activityDurationMs;
    slot->active = true;
}

void PruneStates(unsigned int now) {
    for (auto& state : g_states) {
        if (!state.active) continue;
        CPed* ped = CPools::GetPed(state.ref);
        if (!ped || !ped->IsAlive() || static_cast<int>(now - state.expiresAt) >= 0)
            state = {};
    }
}

void ProcessAmbient(CPlayerPed* player, unsigned int now) {
    PruneStates(now);

    CEntity* entities[kEntityCapacity]{};
    i16 found = 0;
    CWorld::FindObjectsInRange(player->GetPosition(), static_cast<float>(g_cfg.searchRadius),
        true, &found, g_cfg.entityCapacity, entities, false, false, true, false, false);

    int managed = 0;
    for (const auto& state : g_states) if (state.active) ++managed;
    int changed = 0;

    const int hour = CClock::ms_nGameClockHours;
    const int chatChance = (hour >= 10 && hour <= 21) ? g_cfg.chatChance : g_cfg.chatChance / 2;
    const int attractorChance = (hour >= 7 && hour <= 22)
        ? g_cfg.attractorChance : g_cfg.attractorChance / 2;

    for (i16 i = 0; i < found && i < g_cfg.entityCapacity; ++i) {
        if (managed >= g_cfg.maxManagedPeds || changed >= g_cfg.maxNewActivitiesPerScan) break;
        CEntity* entity = entities[i];
        if (!entity || !entity->IsPed()) continue;

        CPed* ped = entity->AsPed();
        if (!IsEligible(ped, player)) continue;

        const int ref = CPools::GetPedRef(ped);
        if (ref < 0) continue;

        PedState* ownSlot = AllocateState();
        if (!ownSlot) break;
        // Reserve the first slot before asking for a second one. Otherwise
        // AllocateState() would hand the same inactive slot to both peds.
        ownSlot->ref = ref;
        ownSlot->expiresAt = now + g_cfg.activityDurationMs;
        ownSlot->active = true;

        const int roll = std::rand() % 100;
        bool assigned = false;

        if (roll < chatChance && managed + 2 <= g_cfg.maxManagedPeds) {
            const int partnerRef = FindChatPartner(ped, player);
            CPed* partner = partnerRef >= 0 ? CPools::GetPed(partnerRef) : nullptr;
            PedState* partnerSlot = partner ? AllocateState() : nullptr;
            if (partner && partnerSlot && IsEligible(partner, player)) {
                const bool first = Command<TASK_CHAT_WITH_CHAR>(ref, partnerRef, 1, 1);
                const bool second = Command<TASK_CHAT_WITH_CHAR>(partnerRef, ref, 1, 1);
                if (first || second) {
                    Register(ownSlot, ref, now);
                    Register(partnerSlot, partnerRef, now);
                    managed += 2;
                    assigned = true;
                    Log("Started paired pedestrian conversation.");
                } else {
                    *partnerSlot = {};
                }
            }
        }

        if (!assigned && roll < chatChance + attractorChance) {
            if (StartAttractor(ped, ref, hour)) {
                Register(ownSlot, ref, now);
                ++managed;
                assigned = true;
                Log("Started native map-attractor activity.");
            }
        }

        if (!assigned && Command<TASK_WANDER_STANDARD>(ref)) {
            Register(ownSlot, ref, now);
            ++managed;
            assigned = true;
            Log("Started native pedestrian path wandering.");
        }

        if (assigned) {
            ++changed;
        } else {
            *ownSlot = {};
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
    if (!player || !player->IsAlive()) return;
    ProcessAmbient(player, now);
}
}

ON_MOD_UNLOAD() {
    if (g_densityCaptured) {
        CPopulation::PedDensityMultiplier = g_originalPedDensity;
        g_appliedPedDensity = g_originalPedDensity;
    }
}

ON_MOD_LOAD() {
    logger->SetTag("SA Living World");
    std::srand(CTimer::GetTimeMS());
    LoadConfig();
    Log("SA Living World 0.2.0 loaded.");
    Events::gameProcessEvent += []() { GameProcess(); };
}
