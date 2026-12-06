#pragma once

#include <memory>
#include <vector>

#include "BaseScene.h"
#include "MapChipField.h"
#include "Vector.h"

class Camera;
class DirectXCommon;
class Enemy;
class GoalClearEffect;
class Input;
class Model;
class ModelCommon;
class Object3d;
class ParticleManager;
class Player;
class SceneEditor;
class SceneManager;
class SkyBox;
class Sprite;
class SrvManager;

class GamePlayScene final : public BaseScene {
public:
  GamePlayScene(SceneManager *sceneManager, Input *input,
                DirectXCommon *dxCommon, SrvManager *srvManager,
                ModelCommon *modelCommon);
  ~GamePlayScene() override;

  GamePlayScene(const GamePlayScene &) = delete;
  GamePlayScene &operator=(const GamePlayScene &) = delete;

  void Initialize() override;
  void Update() override;
  void Draw() override;
  void Finalize() override;

private:
  struct MovingPlatform {
    std::unique_ptr<Object3d> object;
    Vector::Vector3 startPosition{};
    Vector::Vector3 moveDelta{};
    Vector::Vector2 direction{1.0f, 0.0f};
    float distance = 3.0f;
    float speed = 1.0f;
    uint32_t widthBlocks = 1;
  };

  enum class FallingPlatformState {
    Waiting,
    Warning,
    Falling,
    Hidden,
  };

  struct FallingPlatform {
    std::unique_ptr<Object3d> object;
    Vector::Vector3 startPosition{};
    Vector::Vector3 moveDelta{};
    FallingPlatformState state = FallingPlatformState::Waiting;
    float timer = 0.0f;
    float fallDelay = 0.7f;
    float fallSpeed = 12.0f;
    float respawnDelay = 2.0f;
    uint32_t widthBlocks = 1;
    bool respawn = true;
  };

  std::unique_ptr<Object3d> CreateMapObject(Model *model,
                                             const Vector::Vector3 &position);
  void GenerateMapObjects();
  void GenerateEnemies();
  void RegisterEditorObjects();
  void CheckPlayerEnemyCollisions();
  bool CheckPlayerHazardCollision() const;
  bool CheckPlayerGoalCollision() const;
  void BeginPlayerDeath(const Vector::Vector3 &enemyPosition);
  void ResolveDeathAnimationMapCollision(
      const Vector::Vector3 &movement);
  void RespawnPlayer();
  void UpdateCamera();
  void UpdateBackToTitleSpritePosition();

  SceneManager *sceneManager = nullptr;
  Input *input = nullptr;
  DirectXCommon *dxCommon = nullptr;
  SrvManager *srvManager = nullptr;
  ModelCommon *modelCommon = nullptr;

  std::unique_ptr<MapChipField> mapChipField;
  std::unique_ptr<Model> blockModel;
  std::unique_ptr<Model> goalModel;
  std::unique_ptr<Model> needleModel;
  std::unique_ptr<Model> playerModel;
  std::unique_ptr<Model> enemyModel;
  std::unique_ptr<Camera> camera;
  std::unique_ptr<SkyBox> skyBox;
  std::unique_ptr<Sprite> backToTitleSprite;
  std::unique_ptr<GoalClearEffect> goalClearEffect;
  std::unique_ptr<ParticleManager> introSparkParticles;
  std::unique_ptr<ParticleManager> doubleJumpTrailParticles;
  std::unique_ptr<ParticleManager> deathSmokeParticles;
  std::unique_ptr<ParticleManager> deathBurstParticles;
  std::unique_ptr<ParticleManager> deathSparkParticles;
  std::unique_ptr<Player> player;
  std::unique_ptr<SceneEditor> sceneEditor;
  std::vector<std::unique_ptr<Enemy>> enemies;

  std::vector<std::unique_ptr<Object3d>> blockObjects;
  std::vector<std::unique_ptr<Object3d>> goalObjects;
  std::vector<std::unique_ptr<Object3d>> needleObjects;
  std::vector<MovingPlatform> movingPlatforms;
  std::vector<FallingPlatform> fallingPlatforms;
  std::vector<MapChipRect> hazardColliders;
  std::vector<MapChipRect> goalColliders;

  Vector::Vector3 cameraPosition{20.0f, 16.0f, -50.0f};
  Vector::Vector3 backToTitleWorldPosition{};
  float movingPlatformTime = 0.0f;
  float introCameraProgress = 0.0f;
  float introPlayerSpinProgress = 0.0f;
  float playerDeathTimer = 0.0f;
  float deathSmokeTimer = 0.0f;
  float deathRotationZ = 0.0f;
  float cameraShakeTimer = 0.0f;
  float doubleJumpTrailTimer = 0.0f;
  bool introSparkEmitted = false;
  bool isPlayerDying = false;
  bool hasPlayerExploded = false;

  Vector::Vector3 deathAnimationPosition{};
  Vector::Vector3 deathAnimationVelocity{};

  static constexpr float kKnockbackDuration = 0.72f;
  static constexpr float kExplosionDuration = 0.55f;
  static constexpr float kCameraShakeDuration = 0.28f;
};
