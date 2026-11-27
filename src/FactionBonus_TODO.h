// FactionBonus_TODO.h - milestone 2 stub. Author: PZA. Part of LEAF (GPLv3 or later).
//
// TODO(a): +0.5 Holy Nation relation bonus for the wearer's faction while the
//          beads are worn.  NOTHING HERE IS ACTIVE YET - the functions are no-ops.
//
// ---------------------------------------------------------------------------
// KenshiLib API (exact declarations, KenshiLib/Include/kenshi/...):
//   RootObjectBase.h  virtual Faction* getFaction() const;               // wearer's faction (pointer return: safe under v143)
//   GameWorld.h       FactionManager* factionMgr; // 0x4A8 Member         // ou->factionMgr (raw offset under v143)
//   Faction.h         const lektor<Faction*>* FactionManager::getAllFactions();
//   Faction.h         Faction* FactionManager::getFactionByStringID(const std::string& sid); // v100 ONLY (std::string arg)
//   Faction.h         Faction* FactionManager::getFactionByName(const std::string& name);    // v100 ONLY
//   Faction.h         const std::string& Faction::getName();              // returns ref -> read with leaf::ReadKenshiString
//   Faction.h         FactionRelations* relations; // 0x78 Member         // raw offset under v143
//   FactionRelations.h float FactionRelations::getFactionRelation(Faction* p);
//   FactionRelations.h void  FactionRelations::setRelation(Faction* who, float setTo);
//   FactionRelations.h virtual void FactionRelations::affectRelations(Faction* p, float amount, float mult);
//   Globals.h         __declspec(dllimport) GameWorld* ou;                 // global game world
//
// Planned calls (v143-safe form):
//   Faction* wearerFac = wearer->getFaction();
//   FactionManager* fm  = leaf::ReadAt<FactionManager*>(gameWorld, leaf::OFF_GameWorld_factionMgr);
//   const lektor<Faction*>* all = fm->getAllFactions();
//   for each Faction* f in *all:
//       char nm[128]; leaf::ReadKenshiString(&f->getName(), nm, sizeof nm);
//       if (strcmp(nm, HOLY_NATION_NAME) == 0) holy = f;
//   FactionRelations* holyRel = leaf::ReadAt<FactionRelations*>(holy, leaf::OFF_Faction_relations);
//   float before = holyRel->getFactionRelation(wearerFac);
//   holyRel->setRelation(wearerFac, before + 0.5f);
//   // and the reverse direction if Kenshi does not mirror it automatically:
//   FactionRelations* wRel = leaf::ReadAt<FactionRelations*>(wearerFac, leaf::OFF_Faction_relations);
//   wRel->setRelation(holy, wRel->getFactionRelation(holy) + 0.5f);
//
// Design notes:
//   * Apply the +0.5 ONCE per faction when its first wearer appears, remove it
//     when its last wearer is gone (keep a small map Faction* -> applied delta).
//     Do NOT add 0.5 every scan or the relation will climb forever.
//   * setRelation() values are saved into the save game. If the game is saved
//     while the bonus is applied and the plugin is later removed, the +0.5 is
//     baked in. Acceptable for 0.5 on a -100..100 scale, but worth knowing.
//   * Alternative to setRelation: affectRelations(wearerFac, 0.5f, 1.0f) - but
//     the meaning of 'mult' is not documented; test before relying on it.
//   * UNVERIFIED: the Holy Nation's exact faction name/stringID. Look it up in the
//     FCS (Factions list) - expected display name "The Holy Nation". Prefer matching
//     on GameData stringID (via Faction's GameData) once that accessor is confirmed.
//   * Run only on the main thread (inside the mainLoop hook), never from a worker thread.
// ---------------------------------------------------------------------------
#pragma once

class Character;
class GameWorld;

namespace leaf
{
    static const char* const HOLY_NATION_NAME = "The Holy Nation";   // UNVERIFIED - check in FCS
    static const float       HOLY_NATION_BONUS = 0.5f;

    // Called once per scan for every wearer. TODO(a): implement per notes above.
    inline void FactionBonus_OnWearerSeen(GameWorld* /*world*/, Character* /*wearer*/) {}

    // Called once at the end of every scan. TODO(a): revert bonuses for factions
    // that no longer have any wearer.
    inline void FactionBonus_EndScan(GameWorld* /*world*/) {}
}
