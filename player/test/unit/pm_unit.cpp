/* SPDX-License-Identifier: GPL-2.0-or-later
 * OpenMerc player module - host unit tests of rules that need no engine: the time-seeded random function, armor,
 * ammunition limits, item slots, the state-block layout.
 * Implements: SPEC-600 (Behaviour 1 test vectors), SPEC-601 (Behaviour 2-4 test vectors, Interface 3)
 */
#include <stdio.h>
#include <string.h>
#include "../../src/pm_local.h"

using namespace om;

static int g_fail;
#define CHECK(cond)                                                                                           \
    do {                                                                                                      \
        if (!(cond)) {                                                                                        \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);                                             \
            g_fail++;                                                                                         \
        }                                                                                                     \
    } while (0)

extern "C" PlayerExport *GetPlayerServerAPI(PlayerCommonImport *, PlayerServerImport *);

static float s_time;

int main()
{
    /* SPEC-600 Behaviour 1 vectors */
    CHECK(PRandomAt(1.0f, 0, 100) == 4);
    CHECK(PRandomAt(12.34f, 0, 100) == 61);
    CHECK(PRandomAt(5.0f, 3, 3) == 3);
    CHECK(PRandomAt(5.0f, 7, 2) == 7);

    PlayerServerImport sv;
    memset(&sv, 0, sizeof(sv));
    sv.time = &s_time;
    PlayerExport *ex = GetPlayerServerAPI(NULL, &sv);
    CHECK(ex && ex->version == 1);
    Inventory *inv = (Inventory *)ex->NewInventory();
    CHECK(inv != NULL);
    if (sizeof(void *) == 4) {
        /* the 32-bit object layout of SPEC-601 (the original game module reads it); 64-bit builds pair
           only with the open game module, which uses the natural layout of the same declarations */
        CHECK(sizeof(Inventory) == 668);
        CHECK((char *)&inv->st - (char *)inv == 0x1C);
        CHECK((char *)&inv->st.curWeapon - (char *)inv == 0x2C);
        CHECK((char *)&inv->st.inst - (char *)inv == 0x14C);
        CHECK((char *)&inv->st.spread - (char *)inv == 0x270);
    }

    /* SPEC-601 Behaviour 3 vectors */
    inv->st.armor = 50;
    CHECK(inv->AbsorbDamage(30, 0.f, 0.f) == 0 && inv->st.armor == 20);
    inv->st.armor = 20;
    CHECK(inv->AbsorbDamage(30, 1.f, 0.5f) == 5 && inv->st.armor == 0);
    CHECK(inv->AddArmor(-5) == 0);
    CHECK(inv->AddArmor(150) == 100);
    CHECK(inv->AddArmor(1) == 0);

    /* ammunition limits, fuel into the flamethrower slot */
    CHECK(inv->AddAmmo(AM_KNIFE, 10) && inv->st.ammo[AM_KNIFE] == 6);
    CHECK(!inv->AddAmmo(AM_KNIFE, 1));
    CHECK(inv->AddAmmo(AM_FUEL, 30) && inv->st.slots[SlotOfWeapon(W_FLAMEGUN)].clip == 30);
    CHECK(inv->st.ammo[AM_FUEL] == 0);

    /* Reliable personal skill update: higher reserve, not a refill or a bigger clip. */
    Inventory *peer = (Inventory *)ex->NewInventory();
    CHECK(inv->AddAmmo(AM_9MM, 200));
    inv->SetSurvivalSkills(16);
    CHECK(inv->st.ammo[AM_9MM] == 200);
    CHECK(inv->AddAmmoForWeapon(W_PISTOL1, 90) && inv->st.ammo[AM_9MM] == 250);
    CHECK(!inv->AddAmmo(AM_9MM, 1));
    CHECK(peer->AddAmmo(AM_9MM, 300) && peer->st.ammo[AM_9MM] == 200);
    CHECK(inv->AddAmmo(AM_556, 500) && inv->st.ammo[AM_556] == 375);
    CHECK(inv->AddAmmo(AM_SHELLS, 100) && inv->st.ammo[AM_SHELLS] == 62);
    CHECK(!inv->AddAmmo(AM_KNIFE, 1));
    CHECK(inv->AddAmmo(AM_FUEL, 50) && inv->st.slots[SlotOfWeapon(W_FLAMEGUN)].clip == 60);
    CHECK(inv->TakeAmmo(AM_9MM, 50));
    inv->SetSurvivalSkills(0);
    CHECK(!inv->AddAmmo(AM_9MM, 1));

    /* Primary and alt view kick are personal, not a change to weapon tables. */
    float kick[3] = {0, 2, 3};
    OwnerContext ctx = {};
    ctx.kick = kick;
    peer->SetOwnerContext(&ctx);
    peer->st.curWeapon = W_PISTOL2;
    peer->st.wstate = WS_FIRE1;
    peer->FireNote(false, "");
    CHECK(kick[0] == -5.f);
    peer->SetSurvivalSkills(4 | 16);
    peer->SetSurvivalSkills(4 | 16);
    CHECK(peer->x->nout == 1 && peer->x->out[0].id == 6 && peer->x->out[0].value == 20);
    g_context = 1;
    inv->ClearOutEvents();
    inv->ApplyEvent(peer->x->out[0].id, peer->x->out[0].value);
    CHECK(inv->x->nout == 0 && inv->WeaponKickScale() == .8f && inv->AddAmmo(AM_9MM, 1));
    inv->ApplyEvent(6, 0);
    CHECK(inv->x->nout == 0 && inv->WeaponKickScale() == 1.f);
    g_context = 0;
    peer->FireNote(false, "");
    CHECK(kick[0] == -4.f && kick[1] == 2 && kick[2] == 3);
    peer->st.curWeapon = W_SLUGGER;
    peer->st.wstate = WS_FIRE2;
    peer->FireNote(true, "");
    CHECK(kick[0] == -3.2f);
    peer->SetSurvivalSkills(2 | 8);
    peer->FireNote(true, "");
    CHECK(kick[0] == -4.f);

    /* A late note after a refill must not pay twice, including discard mode. */
    peer->GiveWeapon(W_PISTOL1, 1);
    peer->st.curSlot = SlotOfWeapon(W_PISTOL1);
    peer->st.wstate = WS_RELOAD;
    peer->st.varE = 1;
    peer->st.animWeapon = peer->st.curWeapon = W_PISTOL1;
    peer->x->pendingMagazine = W_PISTOL1;
    peer->FeedMagazine("weapons/gpistol/reloadout");
    CHECK(peer->CurrentClip() == 1 && peer->CurrentReserve() == 200);
    peer->TopUpClips();
    peer->FeedMagazine("weapons/gpistol/reloadin");
    peer->EndOfSequence();
    CHECK(peer->CurrentClip() == 18 && peer->CurrentReserve() == 182 && peer->st.ready);
    peer->CurSlot().clip = 2;
    peer->st.wstate = WS_RELOAD;
    peer->x->pendingMagazine = W_PISTOL1;
    peer->EndOfSequence(); /* no insert note */
    CHECK(peer->CurrentClip() == 18 && peer->CurrentReserve() == 164);
    /* Survival cargo is not a reload. Two 9mm guns share one personal reserve. */
    peer->SetSurvivalSkills(16);
    peer->GiveWeapon(W_MPISTOL, 3);
    peer->GiveWeapon(W_FLAMEGUN, 0);
    peer->st.ammo[AM_KNIFE] = 2;
    peer->st.ammo[AM_ROCKETS] = 1;
    peer->CurSlot().clip = 1;
    peer->st.wstate = WS_RELOAD;
    peer->x->pendingMagazine = W_PISTOL1;
    peer->FillSurvivalCargo();
    peer->FeedMagazine("weapons/gpistol/reloadin");
    peer->EndOfSequence();
    CHECK(peer->CurrentWeapon() == W_PISTOL1 && peer->CurrentClip() == 18 && peer->CurrentReserve() == 250);
    CHECK(peer->st.slots[SlotOfWeapon(W_MPISTOL)].clip == 32 && peer->st.slots[SlotOfWeapon(W_FLAMEGUN)].clip == 60);
    CHECK(peer->st.ammo[AM_KNIFE] == 2 && peer->st.ammo[AM_ROCKETS] == 1);
    peer->FillSurvivalCargo();
    CHECK(peer->CurrentReserve() == 250 && peer->st.ammo[AM_KNIFE] == 2);
    ex->DeleteInventory(peer);

    /* give weapon */
    CHECK(inv->GiveWeapon(W_PISTOL1, -1) && inv->st.slots[1].clip == 18);
    CHECK(!inv->GiveWeapon(W_PISTOL1, 5));
    CHECK(inv->OwnsWeapon(W_PISTOL1));

    /* item slots: limit and refusal */
    CHECK(inv->AddItems(IT_GRENADE, 3, 4));
    CHECK(inv->AddItems(IT_GRENADE, 3, 4) && inv->st.items[0].count == 4);
    CHECK(!inv->AddItems(IT_GRENADE, 1, 4));

    /* item use wait: T = 12 (use at 12.9) -> next use at >= 12.4, i.e. at once at 13.0 */
    inv->st.lastItemUse = 12;
    s_time = 12.3f;
    inv->st.itemRequest = IREQ_USESLOT0;
    inv->ProcessItemRequest();
    CHECK(inv->st.itemRequest == IREQ_USESLOT0); /* still waiting */
    s_time = 13.0f;
    inv->ProcessItemRequest();
    CHECK(inv->st.itemRequest == 0 && inv->st.lastItemUse == 13);

    /* Match-only kits must not displace a full stock inventory. */
    inv->Clear(true);
    for (int type = IT_FPAK; type <= IT_GRENADE; ++type)
        CHECK(inv->AddItems(type, 1, 1));
    CHECK(inv->AddItems(IT_WIRE, 1, 16) && inv->AddItems(IT_BAGS, 2, 2));
    CHECK(!inv->AddItems(IT_BAGS, 1, 2) && inv->SelectedItemType() == IT_BAGS);
    inv->DropSelectedItem();
    CHECK(inv->SelectedItemCount() == 2 && !inv->AddItems(IT_BAGS, -3, -1));
    inv->AdvanceItemSelection(-1);
    CHECK(inv->SelectedItemType() == IT_WIRE);
    inv->AdvanceItemSelection(-1);
    CHECK(inv->SelectedItemType() == IT_GRENADE);
    inv->AdvanceItemSelection(1);
    CHECK(inv->SelectedItemType() == IT_WIRE);
    inv->AdvanceItemSelection(1);
    CHECK(inv->AddItems(IT_BAGS, -1, -1) && inv->SelectedItemCount() == 1);
    CHECK(inv->AddItems(IT_BAGS, -1, -1) && inv->SelectedItemType() == IT_FPAK);
    CHECK(inv->HasItem(IT_WIRE) && !inv->HasItem(IT_BAGS));
    inv->Clear(true);
    CHECK(!inv->HasItem(IT_WIRE) && !inv->SelectedItemType());
    CHECK(inv->AddItems(IT_TURRET, 1, 1) && inv->AddItems(IT_WIRE, 1, 16));
    inv->AdvanceItemSelection(-1);
    CHECK(inv->SelectedItemType() == IT_TURRET);
    inv->RemoveItemType(IT_TURRET);
    CHECK(inv->SelectedItemType() == IT_WIRE && inv->SelectedItemCount() == 1);
    inv->RemoveItemType(IT_WIRE);
    CHECK(!inv->SelectedItemType());
    ex->DeleteInventory(inv);
    printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
