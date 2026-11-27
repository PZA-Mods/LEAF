// Medallion_TODO.h - milestone 3 stub. Author: PZA. Part of LEAF (GPLv3 or later).
//
// TODO(b): a swinging (pendulum-simulated) medallion hanging from the
//          "Bip01 Spine2" bone of every wearer.  NOTHING HERE IS ACTIVE YET.
//
// ---------------------------------------------------------------------------
// Accessors (exact declarations):
//   KenshiLib/Include/kenshi/Character.h
//       AppearanceBase* getAppearance();                         // RVA 0x645C0
//       Ogre::Vector3 getBoneWorldPosition(const std::string&);  // v100 ONLY (std::string arg)
//   KenshiLib/Include/kenshi/Appearance.h  (class AppearanceBase)
//       Ogre::SceneNode* getSceneNode() const;                   // character root node
//       Ogre::OldSkeletonInstance* getSkeleton() const;          // USE THIS skeleton
//       Ogre::Entity* getBody() const;                           // body mesh entity
//   KenshiLib/Include/ogre/OgreSkeleton.h (OldSkeletonInstance derives from Ogre::Skeleton)
//       virtual OldBone* getBone(const String& name) const;   -> v100 ONLY (Ogre::String == std::string)
//       virtual OldBone* getBone(unsigned short handle) const;
//       virtual unsigned short getNumBones(void) const;      -> v143-safe lookup loop,
//           compare OldBone::getName() (const String&) with leaf::ReadKenshiString
//       OldNode::_getDerivedPosition() / _getDerivedOrientation()   (bone, model space)
//       SceneNode::createChildSceneNode(), SceneManager::createEntity(...), Entity::attachObjectToBone(...)
//   Direct Control (smokefoolius/Kenshi-Direct-Control, WASDCombatPlugin.cpp) notes that
//   the skeleton MUST come from AppearanceBase::getSkeleton(); Entity::getSkeleton()
//   on the body entity returns a different instance.
//
// Plan:
//   1. On first sight of a wearer: ap = c->getAppearance(); root = ap->getSceneNode();
//      sk = ap->getSkeleton(); find bone "Bip01 Spine2"; sm = root->getCreator();
//      medNode = root->createChildSceneNode(); medEnt = sm->createEntity(<medallion mesh>);
//      medNode->attachObject(medEnt).  Remember it keyed by the character's hand
//      (RootObjectBase::getHandle()), NOT by raw Character* (pointers go stale on
//      unload/load - re-validate against getCharacterUpdateList() every frame).
//   2. Every frame (mainLoop hook, main thread, skip when paused/loading):
//        pivot = bone->_getDerivedPosition() (+ chest offset), in root-node space;
//        2-axis damped pendulum, semi-implicit Euler, dt clamped to <= 1/30 s:
//          a  = -(g/L)*sin(theta) - damping*omega - (pivotAccel . tangent)/L
//          omega += a*dt;  theta += omega*dt;
//        medNode->setPosition(pivot + L*dir(theta)); medNode->setOrientation(...).
//   3. On unequip / character gone: detach + destroy entity and node.
//
// UNCERTAIN / CHECK FIRST:
//   * Kenshi runs a modified Ogre ("Old*" skeleton API). In KenshiLib's headers the
//     entity class is plain Ogre::Entity (OgreEntity.h, namespace Ogre), as used by
//     Direct Control; the exact createEntity overloads still need checking.
//   * Under v143, inline Ogre header code that touches OGRE_HashMap / std members
//     (e.g. OldNode child maps) reads the wrong layout - only call exported Ogre
//     functions, or build this milestone with v100.
//   * Which mesh to use (needs a .mesh in the mod's data folder + resource location).
//   * The 'time' argument of GameWorld::mainLoop_GPUSensitiveStuff(float) - units
//     and whether it is already scaled by game speed - verify by logging it.
// ---------------------------------------------------------------------------
#pragma once

class Character;
class GameWorld;

namespace leaf
{
    static const char* const MEDALLION_BONE = "Bip01 Spine2";

    // Called once per scan for every wearer. TODO(b): create medallion if missing.
    inline void Medallion_OnWearerSeen(GameWorld* /*world*/, Character* /*wearer*/) {}

    // Called every frame. TODO(b): step pendulums, remove medallions of ex-wearers.
    inline void Medallion_FrameUpdate(GameWorld* /*world*/, float /*time*/) {}
}
