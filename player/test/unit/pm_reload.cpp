// SPDX-License-Identifier: GPL-2.0-or-later
/* Run after building pm_unit and omghoul_test (b=$OM_BUILD_DIR):
   c++ -std=c++17 -DOM_PLAYER_USE_ENGINE_GHOUL player/test/unit/pm_reload.cpp \
     "$b"/player/CMakeFiles/pm_unit.dir/src/pm_*.cpp.o engine/src/ghoul/tests/test_util.cpp \
     "$b"/engine/src/ghoul/libomghoul.a -pthread -o "$b"/pm_reload && "$b"/pm_reload
*/
#include "../../../engine/src/ghoul/tests/test_common.h"
#include "../../../engine/src/ghoul/tests/synth.h"
#include "../../src/pm_local.h"

using namespace om;
extern "C" PlayerExport *GetPlayerServerAPI(PlayerCommonImport *, PlayerServerImport *);

static float now;
struct Sounds : IGhoulCallback {
    std::vector<int> times;
    bool Event(uint32_t, void *, float t, const void *) override
    {
        times.push_back((int)std::lround(t * 1000));
        return true;
    }
};

int main()
{
    InstallHost("");
    IGhoulSystem *sys = (IGhoulSystem *)OMGhoul_GetSystem(OM_GHOUL_SERVER);
    IGhoulObject *obj = sys->CreateObject();
    SynModel model;
    model.nodes.push_back({"mesh", "", 1});
    model.seqs = {{"reload_a", 100.f, 0, 13, {{200, "sound", "pullout"}, {500, "sound", "weapons/dpistol/putin"},
                                             {1000, "sound", "cock"}}},
                  {"idle_a", 100.f, 13, 4, {}}, {"fire1_a", 100.f, 17, 5, {}}};
    g_host.overlay["GHOUL/WEAPON/INVIEW/PISTOL2/RELOAD_A.GHB"] = BuildSynthetic(model);
    obj->RegisterSequence("Ghoul/Weapon/Inview/Pistol2/reload_a.ghl", true);
    obj->FinishRegistration(false);
    PlayerServerImport sv = {};
    sv.time = &now;
    PlayerExport *ex = GetPlayerServerAPI(nullptr, &sv);
    for (int mask : {0, 1, 21, 1, 0}) {
        auto *inv = (Inventory *)ex->NewInventory();
        inv->GiveWeapon(W_PISTOL2, 3);
        inv->st.curSlot = SlotOfWeapon(W_PISTOL2);
        inv->st.curWeapon = inv->st.animWeapon = W_PISTOL2;
        inv->AddAmmo(AM_44, 10);
        inv->SetSurvivalSkills(mask);
        auto *inst = inv->st.inst = obj->CreateInstance();
        SetupViewInstance(inst, inv);
        Sounds sounds;
        inst->AddNoteCallback(&sounds, obj->FindNote("sound"));
        now = 0;
        CHECK(inv->StartReload(false), "reload start");
        const int end = mask ? 960 : 1200;
        for (int ms = 0; ms <= end; ms += 10) {
            now = ms * .001f;
            inst->ProcessEvents(now + .001f);
            if (ms == 0 || ms == 390 || ms == 400 || ms == end - 10 || ms == end) {
                bool loaded = !mask || ms >= 400;
                CHECK(inv->CurSlot().clip == (loaded ? 9 : 3) && inv->st.ammo[AM_44] == (loaded ? 4 : 10),
                      "feed mask=%d at %d ms", mask, ms);
                CHECK(!!inv->st.ready == (ms == end), "ready mask=%d at %d ms", mask, ms);
            }
        }
        std::vector<int> expected = mask ? std::vector<int>{161, 401, 801} : std::vector<int>{201, 501, 1001};
        CHECK(sounds.times == expected, "sound times mask=%d", mask);
        std::printf("mask=%d end=%d ready=%d clip=%d reserve=%d notes:", mask, end, inv->st.ready,
                    inv->CurSlot().clip, inv->st.ammo[AM_44]);
        for (int ms : sounds.times) std::printf(" %d", ms);
        std::puts("");
        CHECK(inv->StartAttack(false, true) && inst->GetSpeed() == 4, "no speed leak to shot");
        inst->Destroy();
        ex->DeleteInventory(inv);
    }
    obj->Destroy();

    // Server ticks are coarser than the shortened shell loop. Keep the fractional
    // part across phases, not an extra tick of rounding for every shell.
    obj = sys->CreateObject();
    model.seqs = {{"reload_1", 100.f, 0, 3, {}}, {"reload_loop", 100.f, 3, 3, {{67, "sound", "putin"}}},
                  {"reload_2", 50.f, 6, 10, {{150, "sound", "cock"}}}, {"idle", 100.f, 16, 4, {}}};
    g_host.overlay["GHOUL/WEAPON/INVIEW/SHOTGUN/RELOAD_1.GHB"] = BuildSynthetic(model);
    obj->RegisterSequence("Ghoul/Weapon/Inview/Shotgun/reload_1.ghl", true);
    obj->FinishRegistration(false);
    for (int mask : {0, 1}) {
        auto *inv = (Inventory *)ex->NewInventory();
        inv->GiveWeapon(W_SHOTGUN, 2);
        inv->st.curSlot = SlotOfWeapon(W_SHOTGUN);
        inv->st.curWeapon = inv->st.animWeapon = W_SHOTGUN;
        inv->AddAmmo(AM_SHELLS, 10);
        inv->SetSurvivalSkills(mask);
        auto *inst = inv->st.inst = obj->CreateInstance();
        SetupViewInstance(inst, inv);
        now = 0;
        CHECK(inv->StartReload(true), "shotgun start");
        int ms = 0;
        while (inv->st.wstate == WS_RELOAD && ms < 3000) {
            ms += 100;
            now = ms * .001f;
            inst->ProcessEvents(now + .001f);
            CHECK(inv->CurSlot().clip + inv->st.ammo[AM_SHELLS] == 12, "shell conservation");
        }
        // SPEC-AMEND-006: 1 start + 7 loops + 450 ms finish = 2050 ms, 1640 with skill.
        CHECK(ms == (mask ? 1700 : 2100), "shotgun mask=%d end=%d", mask, ms);
        CHECK(inv->CurSlot().clip == 8 && inv->st.ammo[AM_SHELLS] == 4, "shotgun ammo");
        std::printf("shotgun mask=%d end=%d clip=%d reserve=%d\n", mask, ms, inv->CurSlot().clip, inv->st.ammo[AM_SHELLS]);
        inst->Destroy();
        ex->DeleteInventory(inv);
    }
    obj->Destroy();
    // The belt visibility note can precede the actual insert sound.
    obj = sys->CreateObject();
    model.nodes[0].name = "BULLET1";
    model.seqs = {{"reload", 100.f, 0, 11, {{650, "shellbullets", ""}, {750, "sound", "weapons/mgun/reload"}}}};
    g_host.overlay["GHOUL/WEAPON/INVIEW/MACHINEGUN/RELOAD.GHB"] = BuildSynthetic(model);
    obj->RegisterSequence("Ghoul/Weapon/Inview/Machinegun/reload.ghl", false);
    obj->FinishRegistration(false);
    auto *inv = (Inventory *)ex->NewInventory();
    inv->GiveWeapon(W_MACHINEGUN, 0);
    inv->st.curSlot = SlotOfWeapon(W_MACHINEGUN);
    inv->st.curWeapon = inv->st.animWeapon = W_MACHINEGUN;
    inv->AddAmmo(AM_556, 30);
    inv->SetSurvivalSkills(1);
    auto *inst = inv->st.inst = obj->CreateInstance();
    SetupViewInstance(inst, inv);
    auto belt = obj->FindPart("BULLET1");
    inst->SetPartOnOff(belt, false);
    now = 0;
    CHECK(belt && !inst->IsPartOn(belt) && inv->StartReload(true), "empty belt");
    inst->ProcessEvents(.521f);
    inst->ProcessEvents(.601f);
    CHECK(inv->CurrentClip() == 30 && !inv->CurrentReserve(), "belt paid");
    CHECK(inst->IsPartOn(belt), "belt visible after feed");
    inst->Destroy();
    ex->DeleteInventory(inv);
    obj->Destroy();
    OMGhoul_Shutdown();
    std::printf("%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail != 0;
}
