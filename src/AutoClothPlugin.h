// AutoClothPlugin.h - the plugin side of the BONE route of auto-cloth (src/AutoClothBones.cpp). Author: PZA. Part of LEAF (GPLv3 or later).
//
// ChainRig.cpp's garment copies (ClothCopy=1, method 1) call these at five places:
//   Frame()      once per frame, before the copies: dt (0 = paused), collects finished rig jobs, registers the cache folder
//   Gate()       before a copy is made: 0 = not this route (copy as before), 1 = rig ready, 2 = wait (rig being made)
//   RigMesh()    in CreateCopy: the rigged mesh to create the copy from (empty = the garment's own mesh)
//   Attach()     after the copy's bones are matched: checks its skeleton against the rig, makes the cloth driver
//   Pose()       every frame in UpdateCopy, instead of the plain body-matrix copy: body + cloth bone matrices
//   Release()    when a copy is destroyed
//   Current()    does an existing copy still match the route (rebuilt once when a rig becomes ready / the route is switched)
// Everything that touches Kenshi or Ogre memory runs under SEH; a fault turns the route off for that garment, logged.
#pragma once
#include <string>
#include <vector>

namespace Ogre { class Entity; class OldSkeletonInstance; }

namespace leaf { namespace acbp {

typedef int (*ReadFn)(const std::string& name, std::vector<unsigned char>& out);   // 1 read, 0 not found, -1 fault
typedef void (*LogFn)(const char* line);

void SetHost(ReadFn read, LogFn log, LogFn err);
void Frame(float dt);
// kind (acb::KIND_*, AutoClothGame.h): 0 garment; 1 = a rigid backpack (PackSway): its rig holds only the strap tassels
// (LooseParams::packStraps, 2026-11-15); 2 = headwear: only its tails (LooseParams::headTails, 2026-11-16). A bool true still means pack.
int  Gate(Ogre::Entity* src, Ogre::Entity* body, Ogre::OldSkeletonInstance* bodySk, const char* who, int kind = 0, bool forceSheet = false,
           int pinMode = 0, bool wrap = false);   // pinMode / wrap: leaf.json "pin" / "wrap" (auto-rig v2; 0 / false = the legacy rules)
std::string RigMesh(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk);
void* Attach(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, Ogre::Entity* copy, Ogre::OldSkeletonInstance* copySk, const char* who);
// m2s: the copy's host node, model -> scene: position (3), orientation (w, x, y, z), uniform scale; wind: scene units / s^2
// swayBone / swayS (row-major 3x4, bind space): a rigged pack's sway, applied to that body bone BEFORE the cloth step (the tassels
// hang from the swinging bag) and to the copy's matrix of that bone; -1 / NULL = none. kind: as Gate (the pack tassels' / head tails' swing caps).
int  Pose(void* state, Ogre::Entity* body, Ogre::Entity* copy, const float* pos3, const float* quat4, float scale, const float* wind3, const char* who, int armourClass = -1, int armourMaterial = -1,
          int swayBone = -1, const float* swayS = 0, int kind = 0, bool cloakSheet = false);
void Release(void* state, const char* who);
// Extra colliders for this copy's next Pose (2026-11-17, ClothOverPacks / ClothOverWeapons): bind[] = bone, a(3), b(3), r (8 floats
// each, bind space on that body bone: a worn pack's bag); scene[] = a(3), b(3), r (7 floats each, scene space: a weapon in its
// slot, put on a body bone with that frame's own pose). Replaces the last set; 0 / NULL = none. At most 8 in all.
void SetExtra(void* state, const float* bind, int nBind, const float* scene, int nScene);
bool Current(bool rigged, const char* mesh, Ogre::OldSkeletonInstance* bodySk);
// true while this garment's last refusal was a transient one that will be asked again (PARA 2026-12-10): the caller must not
// mark it failed for the session
bool WillRetry(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk);
void Refuse(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, const char* why);   // the rig can't be used (never retried this session)
std::string Note(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk);              // the route's state for this garment, for the log
float LastSwing(void* state);   // the last 5 s's swing max of a rigged copy (model units), -1 before the first report
std::string PackMesh(Ogre::Entity* src, Ogre::OldSkeletonInstance* bodySk, const char* who);   // PackSway: the worn mesh re-linked to the body skeleton (cache), "" = none

}} // namespace leaf::acbp
