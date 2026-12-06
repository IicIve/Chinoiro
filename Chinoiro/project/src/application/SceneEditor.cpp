#include "SceneEditor.h"

#include <algorithm>
#include <cassert>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>

#ifdef USE_IMGUI
#include "externals/imgui/imgui.h"
#endif

#include "externals/json.hpp"

#include "Camera.h"
#include "Input.h"
#include "MapChipField.h"
#include "MathFunc.h"
#include "Model.h"
#include "ModelManager.h"
#include "Object3d.h"
#include "Object3dCommon.h"

namespace {

constexpr char kScenePath[] = "resources/editor_scene.json";
constexpr char kMapPath[] = "resources/maptip.csv";
constexpr float kRadiansToDegrees = 180.0f / 3.14159265358979323846f;
constexpr float kDegreesToRadians = 3.14159265358979323846f / 180.0f;
constexpr float kRayEpsilon = 0.00001f;

Vector::Vector4 TransformVector4(const Vector::Vector4 &vector,
                                const Matrix::Matrix4x4 &matrix) {
  return {
      vector.x * matrix.m[0][0] + vector.y * matrix.m[1][0] +
          vector.z * matrix.m[2][0] + vector.w * matrix.m[3][0],
      vector.x * matrix.m[0][1] + vector.y * matrix.m[1][1] +
          vector.z * matrix.m[2][1] + vector.w * matrix.m[3][1],
      vector.x * matrix.m[0][2] + vector.y * matrix.m[1][2] +
          vector.z * matrix.m[2][2] + vector.w * matrix.m[3][2],
      vector.x * matrix.m[0][3] + vector.y * matrix.m[1][3] +
          vector.z * matrix.m[2][3] + vector.w * matrix.m[3][3],
  };
}

} // namespace

SceneEditor::~SceneEditor() = default;

void SceneEditor::Initialize(Camera *camera, Input *input) {
  assert(camera);
  assert(input);
  this->camera = camera;
  this->input = input;
#ifdef USE_IMGUI
  mode = Mode::Edit;
  visible = true;
  status = "Edit Mode - place and edit objects";
#else
  // ReleaseではエディターUIが無いため、必ずゲーム実行状態で開始する。
  mode = Mode::Play;
  visible = false;
  status = "Play Mode";
#endif
  pauseGame = false;
  editorCameraInitialized = false;
  RefreshAssets();
}

void SceneEditor::Update(const Vector::Vector3 &spawnPosition) {
  assert(input);
#ifdef USE_IMGUI
  if (input->TriggerKey(DIK_F1)) {
    visible = !visible;
  }
  if (input->TriggerKey(DIK_F2)) {
    SetMode(mode == Mode::Edit ? Mode::Play : Mode::Edit);
  }
#endif

  UpdateEditorCamera();
  DrawUI(spawnPosition);
  for (EditorObject &editorObject : objects) {
    editorObject.object->Update();
  }
}

void SceneEditor::Draw() const {
  for (const EditorObject &editorObject : objects) {
    editorObject.object->Draw();
  }
}

void SceneEditor::Finalize() {
  sceneObjects.clear();
  objects.clear();
  assets.clear();
  mapChipField = nullptr;
  onMapChanged = {};
  camera = nullptr;
  input = nullptr;
}

void SceneEditor::RegisterTileMap(MapChipField *newMapChipField,
                                  std::function<void()> newOnMapChanged) {
  assert(newMapChipField);
  mapChipField = newMapChipField;
  onMapChanged = std::move(newOnMapChanged);
  tileMapWidth = static_cast<int>(mapChipField->GetNumBlockHorizontal());
  tileMapHeight = static_cast<int>(mapChipField->GetNumBlockVertical());
}

bool SceneEditor::PaintTile(uint32_t x, uint32_t y, int tileType) {
  if (!mapChipField) {
    return false;
  }
  const MapChipType type = static_cast<MapChipType>(tileType);
  const bool changed = mapChipField->SetMapChipTypeByIndex(x, y, type);
  if (type == MapChipType::MovingPlatform) {
    selectedMovingPlatformX = static_cast<int>(x);
    selectedMovingPlatformY = static_cast<int>(y);
    selectedObject = -1;
    selectedSceneObject = -1;
    selectedFallingPlatformX = -1;
    selectedFallingPlatformY = -1;
  } else if (type == MapChipType::FallingPlatform) {
    selectedFallingPlatformX = static_cast<int>(x);
    selectedFallingPlatformY = static_cast<int>(y);
    selectedObject = -1;
    selectedSceneObject = -1;
    selectedMovingPlatformX = -1;
    selectedMovingPlatformY = -1;
  } else if (selectedMovingPlatformX == static_cast<int>(x) &&
             selectedMovingPlatformY == static_cast<int>(y)) {
    selectedMovingPlatformX = -1;
    selectedMovingPlatformY = -1;
  } else if (selectedFallingPlatformX == static_cast<int>(x) &&
             selectedFallingPlatformY == static_cast<int>(y)) {
    selectedFallingPlatformX = -1;
    selectedFallingPlatformY = -1;
  }
  return changed;
}

void SceneEditor::ClearSceneObjects() {
  sceneObjects.clear();
  selectedSceneObject = -1;
}

void SceneEditor::RegisterSceneObject(
    const std::string &name,
    std::function<Vector::Vector3()> getPosition,
    std::function<void(const Vector::Vector3 &)> setPosition) {
  assert(getPosition);
  assert(setPosition);
  sceneObjects.push_back({name, std::move(getPosition),
                          std::move(setPosition)});
}

void SceneEditor::SetMode(Mode newMode) {
  mode = newMode;
  pauseGame = false;
  editorCameraInitialized = false;
  status = mode == Mode::Edit
               ? "Edit Mode - game logic and collisions are stopped"
               : "Play Mode - game logic and collisions are running";
}

void SceneEditor::UpdateEditorCamera() {
  if (mode != Mode::Edit) {
    editorCameraInitialized = false;
    return;
  }

  if (!editorCameraInitialized) {
    editorCameraPosition = camera->GetTranslate();
    editorCameraInitialized = true;
  }

  // DirectInputの2番ボタンはホイール（中ボタン）。キャンバスを
  // つかんで動かす感覚になるよう、ドラッグと逆向きへカメラを移す。
  if (input->PushMouse(2)) {
    constexpr float kCameraPanSpeed = 0.08f;
    editorCameraPosition.x -=
        static_cast<float>(input->GetMouseMoveX()) * kCameraPanSpeed;
    editorCameraPosition.y +=
        static_cast<float>(input->GetMouseMoveY()) * kCameraPanSpeed;
  }

  camera->SetTranslate(editorCameraPosition);
  camera->Update();
}

void SceneEditor::RefreshAssets() {
  assets.clear();

  std::error_code error;
  const std::filesystem::path resourceDirectory = "resources";
  std::filesystem::recursive_directory_iterator iterator(resourceDirectory,
                                                          error);
  const std::filesystem::recursive_directory_iterator end;
  while (!error && iterator != end) {
    if (iterator->is_regular_file(error)) {
      std::string extension = iterator->path().extension().string();
      std::transform(extension.begin(), extension.end(), extension.begin(),
                     [](unsigned char character) {
                       return static_cast<char>(std::tolower(character));
                     });
      if (extension == ".obj" || extension == ".gltf") {
        const std::filesystem::path relativePath =
            std::filesystem::relative(iterator->path(), resourceDirectory,
                                      error);
        if (!error) {
          assets.emplace_back(relativePath.generic_string());
        }
      }
    }
    iterator.increment(error);
  }

  std::sort(assets.begin(), assets.end());
  selectedAsset = assets.empty() ? -1 : 0;
  if (error) {
    status = "Could not scan the resources directory";
  }
}

void SceneEditor::AddObject(const std::string &modelPath,
                            const std::string &name,
                            const Vector::Vector3 &translate,
                            const Vector::Vector3 &rotate,
                            const Vector::Vector3 &scale) {
  ModelManager::GetInstance()->LoadModel(modelPath);
  Model *model = ModelManager::GetInstance()->FindModel(modelPath);
  if (!model) {
    status = "Could not load: " + modelPath;
    return;
  }

  EditorObject editorObject;
  editorObject.name = name.empty()
                          ? std::filesystem::path(modelPath).stem().string()
                          : name;
  editorObject.modelPath = modelPath;
  editorObject.object = std::make_unique<Object3d>();
  editorObject.object->Initialize(Object3dCommon::GetInstance());
  editorObject.object->SetModel(model);
  editorObject.object->SetCamera(camera);
  editorObject.object->SetTranslate(translate);
  editorObject.object->SetRotate(rotate);
  editorObject.object->SetScale(scale);
  editorObject.object->Update();

  objects.emplace_back(std::move(editorObject));
  selectedObject = static_cast<int>(objects.size()) - 1;
  selectedMovingPlatformX = -1;
  selectedMovingPlatformY = -1;
  selectedFallingPlatformX = -1;
  selectedFallingPlatformY = -1;
  status = "Added: " + modelPath;
}

void SceneEditor::SaveScene() {
  nlohmann::json document;
  document["name"] = "editor_scene";
  document["objects"] = nlohmann::json::array();

  for (const EditorObject &editorObject : objects) {
    const Vector::Vector3 &translate = editorObject.object->GetTranslate();
    const Vector::Vector3 &rotate = editorObject.object->GetRotate();
    const Vector::Vector3 &scale = editorObject.object->GetScale();
    document["objects"].push_back({
        {"type", "MESH"},
        {"name", editorObject.name},
        {"file_name", editorObject.modelPath},
        {"transform",
         {{"translation", {translate.x, translate.y, translate.z}},
          {"rotation",
           {rotate.x * kRadiansToDegrees, rotate.y * kRadiansToDegrees,
            rotate.z * kRadiansToDegrees}},
          {"scaling", {scale.x, scale.y, scale.z}}}},
    });
  }

  document["scene_objects"] = nlohmann::json::array();
  for (const SceneObject &sceneObject : sceneObjects) {
    const Vector::Vector3 position = sceneObject.getPosition();
    document["scene_objects"].push_back({
        {"name", sceneObject.name},
        {"position", {position.x, position.y, position.z}},
    });
  }

  document["moving_platforms"] = nlohmann::json::array();
  if (mapChipField) {
    for (uint32_t y = 0; y < mapChipField->GetNumBlockVertical(); ++y) {
      for (uint32_t x = 0; x < mapChipField->GetNumBlockHorizontal(); ++x) {
        if (mapChipField->GetMapChipTypeByIndex(x, y) !=
            MapChipType::MovingPlatform) {
          continue;
        }
        const MovingPlatformSettings settings =
            mapChipField->GetMovingPlatformSettings(x, y);
        document["moving_platforms"].push_back({
            {"grid_position", {x, y}},
            {"direction", {settings.direction.x, settings.direction.y}},
            {"distance", settings.distance},
            {"speed", settings.speed},
            {"size_blocks", {settings.widthBlocks, 1}},
        });
      }
    }
  }

  document["falling_platforms"] = nlohmann::json::array();
  if (mapChipField) {
    for (uint32_t y = 0; y < mapChipField->GetNumBlockVertical(); ++y) {
      for (uint32_t x = 0; x < mapChipField->GetNumBlockHorizontal(); ++x) {
        if (mapChipField->GetMapChipTypeByIndex(x, y) !=
            MapChipType::FallingPlatform) {
          continue;
        }
        const FallingPlatformSettings settings =
            mapChipField->GetFallingPlatformSettings(x, y);
        document["falling_platforms"].push_back({
            {"grid_position", {x, y}},
            {"size_blocks", {settings.widthBlocks, 1}},
            {"fall_delay", settings.fallDelay},
            {"fall_speed", settings.fallSpeed},
            {"respawn_delay", settings.respawnDelay},
            {"respawn", settings.respawn},
        });
      }
    }
  }

  std::ofstream output(kScenePath);
  if (!output) {
    status = "Could not save editor_scene.json";
    return;
  }
  output << document.dump(2);
  if (mapChipField && !mapChipField->SaveMapChipCsv(kMapPath)) {
    status = "Scene saved, but map save failed";
    return;
  }
  status = "Saved scene and tile map";
}

void SceneEditor::LoadScene() {
  std::ifstream inputFile(kScenePath);
  if (!inputFile) {
    status = "No saved editor scene yet";
    return;
  }

  std::vector<EditorObject> previousObjects = std::move(objects);
  objects.clear();
  selectedObject = -1;

  try {
    nlohmann::json document;
    inputFile >> document;
    for (const nlohmann::json &item :
         document.value("objects", nlohmann::json::array())) {
      if (item.value("type", "") != "MESH") {
        continue;
      }

      const std::string modelPath = item.value("file_name", "");
      if (modelPath.empty()) {
        continue;
      }

      const nlohmann::json &transform = item.at("transform");
      const auto translation = transform.at("translation");
      const auto rotation = transform.at("rotation");
      const auto scaling = transform.at("scaling");
      AddObject(
          modelPath, item.value("name", "Model"),
          {translation.at(0).get<float>(), translation.at(1).get<float>(),
           translation.at(2).get<float>()},
          {rotation.at(0).get<float>() * kDegreesToRadians,
           rotation.at(1).get<float>() * kDegreesToRadians,
           rotation.at(2).get<float>() * kDegreesToRadians},
          {scaling.at(0).get<float>(), scaling.at(1).get<float>(),
           scaling.at(2).get<float>()});
    }

    for (const nlohmann::json &item :
         document.value("scene_objects", nlohmann::json::array())) {
      const std::string name = item.value("name", "");
      const auto position = item.at("position");
      const auto found = std::find_if(
          sceneObjects.begin(), sceneObjects.end(),
          [&name](const SceneObject &sceneObject) {
            return sceneObject.name == name;
          });
      if (found != sceneObjects.end()) {
        found->setPosition(
            {position.at(0).get<float>(), position.at(1).get<float>(),
             position.at(2).get<float>()});
      }
    }
    if (mapChipField) {
      mapChipField->LoadMapChipCsv(kMapPath);
      tileMapWidth =
          static_cast<int>(mapChipField->GetNumBlockHorizontal());
      tileMapHeight =
          static_cast<int>(mapChipField->GetNumBlockVertical());
      for (const nlohmann::json &item :
           document.value("moving_platforms", nlohmann::json::array())) {
        const auto gridPosition = item.at("grid_position");
        const auto direction = item.value("direction",
                                          nlohmann::json::array({1.0f, 0.0f}));
        MovingPlatformSettings settings;
        settings.direction = {direction.at(0).get<float>(),
                              direction.at(1).get<float>()};
        settings.distance = item.value("distance", 3.0f);
        settings.speed = item.value("speed", 1.0f);
        const auto sizeBlocks =
            item.value("size_blocks", nlohmann::json::array({1, 1}));
        settings.widthBlocks = sizeBlocks.at(0).get<uint32_t>();
        mapChipField->SetMovingPlatformSettings(
            gridPosition.at(0).get<uint32_t>(),
            gridPosition.at(1).get<uint32_t>(), settings);
      }
      for (const nlohmann::json &item :
           document.value("falling_platforms", nlohmann::json::array())) {
        const auto gridPosition = item.at("grid_position");
        const auto sizeBlocks =
            item.value("size_blocks", nlohmann::json::array({1, 1}));
        FallingPlatformSettings settings;
        settings.widthBlocks = sizeBlocks.at(0).get<uint32_t>();
        settings.fallDelay = item.value("fall_delay", 0.7f);
        settings.fallSpeed = item.value("fall_speed", 12.0f);
        settings.respawnDelay = item.value("respawn_delay", 2.0f);
        settings.respawn = item.value("respawn", true);
        mapChipField->SetFallingPlatformSettings(
            gridPosition.at(0).get<uint32_t>(),
            gridPosition.at(1).get<uint32_t>(), settings);
      }
      if (onMapChanged) {
        onMapChanged();
      }
    }
    status = "Loaded: resources/editor_scene.json";
  } catch (const std::exception &exception) {
    objects = std::move(previousObjects);
    selectedObject = objects.empty() ? -1 : 0;
    status = std::string("Load failed: ") + exception.what();
  }
}

void SceneEditor::DrawTileMapEditor() {
#ifdef USE_IMGUI
  if (!mapChipField) {
    ImGui::TextDisabled("No tile map is registered");
    return;
  }

  const auto applyResize = [this](int width, int height) {
    width = std::clamp(width, 1,
                       static_cast<int>(MapChipField::kMaxNumBlockHorizontal));
    height = std::clamp(height, 1,
                        static_cast<int>(MapChipField::kMaxNumBlockVertical));
    if (mapChipField->Resize(static_cast<uint32_t>(width),
                             static_cast<uint32_t>(height))) {
      if (onMapChanged) {
        onMapChanged();
      }
      status = "Stage resized (save with Ctrl+S)";
    }
    tileMapWidth = static_cast<int>(mapChipField->GetNumBlockHorizontal());
    tileMapHeight = static_cast<int>(mapChipField->GetNumBlockVertical());
  };

  ImGui::BeginDisabled(mode != Mode::Edit);
  ImGui::TextUnformatted("Stage Size");
  ImGui::SetNextItemWidth(90.0f);
  ImGui::InputInt("Width", &tileMapWidth);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(90.0f);
  ImGui::InputInt("Height", &tileMapHeight);
  ImGui::SameLine();
  if (ImGui::Button("Resize")) {
    pendingTileMapWidth =
        std::clamp(tileMapWidth, 1,
                   static_cast<int>(MapChipField::kMaxNumBlockHorizontal));
    pendingTileMapHeight =
        std::clamp(tileMapHeight, 1,
                   static_cast<int>(MapChipField::kMaxNumBlockVertical));
    const bool isShrinking =
        pendingTileMapWidth <
            static_cast<int>(mapChipField->GetNumBlockHorizontal()) ||
        pendingTileMapHeight <
            static_cast<int>(mapChipField->GetNumBlockVertical());
    if (isShrinking) {
      ImGui::OpenPopup("Confirm Stage Resize");
    } else {
      applyResize(pendingTileMapWidth, pendingTileMapHeight);
    }
  }
  ImGui::TextDisabled("Range: 1-500 wide, 1-100 high");
  ImGui::Separator();
  ImGui::TextUnformatted("Brush");
  ImGui::SameLine();
  ImGui::RadioButton("Ground", &selectedTileType,
                     static_cast<int>(MapChipType::Block));
  ImGui::SameLine();
  ImGui::RadioButton("Goal", &selectedTileType,
                     static_cast<int>(MapChipType::Goal));
  ImGui::SameLine();
  ImGui::RadioButton("Moving Floor", &selectedTileType,
                     static_cast<int>(MapChipType::MovingPlatform));
  ImGui::SameLine();
  ImGui::RadioButton("Falling Floor", &selectedTileType,
                     static_cast<int>(MapChipType::FallingPlatform));
  ImGui::SameLine();
  ImGui::RadioButton("Hole", &selectedTileType,
                     static_cast<int>(MapChipType::Hole));
  ImGui::SameLine();
  ImGui::RadioButton("Needle", &selectedTileType,
                     static_cast<int>(MapChipType::Needle));
  ImGui::SameLine();
  ImGui::RadioButton("Eraser", &selectedTileType,
                     static_cast<int>(MapChipType::Blank));
  ImGui::TextDisabled("Left drag: paint  |  Right drag: erase");
  ImGui::TextDisabled("Hole/Needle: touching them respawns the player");
  ImGui::TextDisabled(
      "Moving Floor: choose its brush and click a tile to edit settings");
  ImGui::TextDisabled(
      "Falling Floor: stand on it to trigger the fall timer");

  if (ImGui::CollapsingHeader("Grid Map", ImGuiTreeNodeFlags_DefaultOpen)) {
    constexpr float kCellSize = 22.0f;
    const float canvasWidth =
        kCellSize * static_cast<float>(mapChipField->GetNumBlockHorizontal());
    const float canvasHeight =
        kCellSize * static_cast<float>(mapChipField->GetNumBlockVertical());

    ImGui::BeginChild("TileMapCanvas", ImVec2(0.0f, 0.0f), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##TileMapGrid", ImVec2(canvasWidth, canvasHeight),
                           ImGuiButtonFlags_MouseButtonLeft |
                               ImGuiButtonFlags_MouseButtonRight);
    ImDrawList *drawList = ImGui::GetWindowDrawList();

    for (uint32_t y = 0; y < mapChipField->GetNumBlockVertical(); ++y) {
      for (uint32_t x = 0; x < mapChipField->GetNumBlockHorizontal(); ++x) {
        const ImVec2 cellMin(origin.x + static_cast<float>(x) * kCellSize,
                             origin.y + static_cast<float>(y) * kCellSize);
        const ImVec2 cellMax(cellMin.x + kCellSize, cellMin.y + kCellSize);
        ImU32 fillColor = IM_COL32(35, 38, 45, 255);
        switch (mapChipField->GetMapChipTypeByIndex(x, y)) {
        case MapChipType::Block:
          fillColor = IM_COL32(90, 150, 85, 255);
          break;
        case MapChipType::Goal:
          fillColor = IM_COL32(245, 190, 45, 255);
          break;
        case MapChipType::MovingPlatform:
          fillColor = IM_COL32(70, 155, 220, 255);
          break;
        case MapChipType::FallingPlatform:
          fillColor = IM_COL32(230, 135, 55, 255);
          break;
        case MapChipType::Hole:
          // Holes are invisible in-game, but remain visible while editing.
          fillColor = IM_COL32(150, 70, 180, 255);
          break;
        case MapChipType::Needle:
          fillColor = IM_COL32(205, 75, 65, 255);
          break;
        case MapChipType::Blank:
          break;
        }
        drawList->AddRectFilled(cellMin, cellMax, fillColor);
        drawList->AddRect(cellMin, cellMax, IM_COL32(75, 80, 90, 255));
      }
    }

    if (ImGui::IsItemHovered() &&
        (ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
         ImGui::IsMouseDown(ImGuiMouseButton_Right))) {
      const ImVec2 mousePosition = ImGui::GetIO().MousePos;
      const int x = static_cast<int>((mousePosition.x - origin.x) / kCellSize);
      const int y = static_cast<int>((mousePosition.y - origin.y) / kCellSize);
      if (x >= 0 && y >= 0 &&
          x < static_cast<int>(mapChipField->GetNumBlockHorizontal()) &&
          y < static_cast<int>(mapChipField->GetNumBlockVertical())) {
        const MapChipType paintType =
            ImGui::IsMouseDown(ImGuiMouseButton_Right)
                ? MapChipType::Blank
                : static_cast<MapChipType>(selectedTileType);
        tileMapDirty |= PaintTile(static_cast<uint32_t>(x),
                                  static_cast<uint32_t>(y),
                                  static_cast<int>(paintType));
      }
    }
    ImGui::EndChild();
  }
  ImGui::EndDisabled();

  if (ImGui::BeginPopupModal("Confirm Stage Resize", nullptr,
                             ImGuiWindowFlags_AlwaysAutoResize)) {
    ImGui::TextUnformatted(
        "Shrinking removes tiles outside the new stage size.\n"
        "This cannot be undone after saving.");
    if (ImGui::Button("Resize", ImVec2(120.0f, 0.0f))) {
      applyResize(pendingTileMapWidth, pendingTileMapHeight);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f))) {
      tileMapWidth =
          static_cast<int>(mapChipField->GetNumBlockHorizontal());
      tileMapHeight =
          static_cast<int>(mapChipField->GetNumBlockVertical());
      ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
  }

#endif
}

void SceneEditor::DrawGameViewTileEditor(float left, float top, float right,
                                         float bottom, float viewportWidth,
                                         float viewportHeight,
                                         bool acceptsMouseInput) {
#ifdef USE_IMGUI
  if (mode != Mode::Edit || !mapChipField || !camera ||
      viewportWidth <= 0.0f || viewportHeight <= 0.0f) {
    return;
  }

  const auto projectToScreen = [this, viewportWidth, viewportHeight](
                                   const Vector::Vector3 &world,
                                   ImVec2 &screen) {
    const Vector::Vector4 clip =
        TransformVector4({world.x, world.y, world.z, 1.0f},
                         camera->GetViewProjectionMatrix());
    if (clip.w <= kRayEpsilon) {
      return false;
    }
    const float inverseW = 1.0f / clip.w;
    screen.x = (clip.x * inverseW + 1.0f) * 0.5f * viewportWidth;
    screen.y = (1.0f - clip.y * inverseW) * 0.5f * viewportHeight;
    return true;
  };

  // ゲーム画面上にもワールド座標のタイル境界を投影する。
  // 見た目だけのグリッドで、クリック判定は下のRay Castingで行う。
  ImDrawList *drawList = ImGui::GetForegroundDrawList();
  drawList->PushClipRect({left, top}, {right, bottom}, true);
  const MapChipRect mapRect = mapChipField->GetMapRect();
  constexpr ImU32 kGridColor = IM_COL32(110, 190, 255, 90);
  for (uint32_t x = 0; x <= mapChipField->GetNumBlockHorizontal(); ++x) {
    const float worldX = mapRect.left +
                         static_cast<float>(x) * MapChipField::kBlockWidth;
    ImVec2 start;
    ImVec2 end;
    if (projectToScreen({worldX, mapRect.bottom, 0.0f}, start) &&
        projectToScreen({worldX, mapRect.top, 0.0f}, end)) {
      drawList->AddLine(start, end, kGridColor);
    }
  }
  for (uint32_t y = 0; y <= mapChipField->GetNumBlockVertical(); ++y) {
    const float worldY = mapRect.bottom +
                         static_cast<float>(y) * MapChipField::kBlockHeight;
    ImVec2 start;
    ImVec2 end;
    if (projectToScreen({mapRect.left, worldY, 0.0f}, start) &&
        projectToScreen({mapRect.right, worldY, 0.0f}, end)) {
      drawList->AddLine(start, end, kGridColor);
    }
  }

  // 選択中の動く床は、中心から両端までの移動範囲と、両端に到達した
  // ときの床の位置をゲーム画面上へ重ねて表示する。
  const bool hasSelectedMovingPlatform =
      selectedMovingPlatformX >= 0 && selectedMovingPlatformY >= 0 &&
      mapChipField->GetMapChipTypeByIndex(
          static_cast<uint32_t>(selectedMovingPlatformX),
          static_cast<uint32_t>(selectedMovingPlatformY)) ==
          MapChipType::MovingPlatform;
  if (hasSelectedMovingPlatform) {
    const uint32_t selectedX =
        static_cast<uint32_t>(selectedMovingPlatformX);
    const uint32_t selectedY =
        static_cast<uint32_t>(selectedMovingPlatformY);
    const Vector::Vector3 anchor =
        mapChipField->GetMapChipPositionByIndex(selectedX, selectedY);
    const MovingPlatformSettings settings =
        mapChipField->GetMovingPlatformSettings(selectedX, selectedY);
    Vector::Vector3 center = anchor;
    center.x += static_cast<float>(settings.widthBlocks - 1) *
                MapChipField::kBlockWidth / 2.0f;
    const Vector::Vector3 rangeOffset = {
        settings.direction.x * settings.distance,
        settings.direction.y * settings.distance,
        0.0f,
    };
    const Vector::Vector3 rangeStart = {
        center.x - rangeOffset.x,
        center.y - rangeOffset.y,
        center.z,
    };
    const Vector::Vector3 rangeEnd = {
        center.x + rangeOffset.x,
        center.y + rangeOffset.y,
        center.z,
    };

    ImVec2 startScreen;
    ImVec2 centerScreen;
    ImVec2 endScreen;
    if (projectToScreen(rangeStart, startScreen) &&
        projectToScreen(center, centerScreen) &&
        projectToScreen(rangeEnd, endScreen)) {
      constexpr ImU32 kRangeColor = IM_COL32(255, 210, 45, 245);
      constexpr ImU32 kGhostFillColor = IM_COL32(60, 210, 255, 70);
      constexpr ImU32 kGhostOutlineColor = IM_COL32(80, 225, 255, 230);
      drawList->AddLine(startScreen, endScreen, kRangeColor, 3.0f);
      drawList->AddCircleFilled(startScreen, 6.0f, kRangeColor);
      drawList->AddCircleFilled(endScreen, 6.0f, kRangeColor);
      drawList->AddCircleFilled(centerScreen, 4.0f,
                                IM_COL32(255, 255, 255, 245));

      const auto drawPlatformGhost = [&](const Vector::Vector3 &position) {
        const float halfWidth =
            MapChipField::kBlockWidth *
            static_cast<float>(settings.widthBlocks) / 2.0f;
        const float halfHeight = MapChipField::kBlockHeight / 2.0f;
        ImVec2 ghostCorners[4];
        if (projectToScreen(
                {position.x - halfWidth, position.y + halfHeight, position.z},
                ghostCorners[0]) &&
            projectToScreen(
                {position.x + halfWidth, position.y + halfHeight, position.z},
                ghostCorners[1]) &&
            projectToScreen(
                {position.x + halfWidth, position.y - halfHeight, position.z},
                ghostCorners[2]) &&
            projectToScreen(
                {position.x - halfWidth, position.y - halfHeight, position.z},
                ghostCorners[3])) {
          drawList->AddQuadFilled(ghostCorners[0], ghostCorners[1],
                                  ghostCorners[2], ghostCorners[3],
                                  kGhostFillColor);
          drawList->AddQuad(ghostCorners[0], ghostCorners[1], ghostCorners[2],
                            ghostCorners[3], kGhostOutlineColor, 2.0f);
        }
      };
      drawPlatformGhost(rangeStart);
      drawPlatformGhost(rangeEnd);

      char rangeLabel[96] = {};
      std::snprintf(rangeLabel, sizeof(rangeLabel),
                    "Width %u blocks / Move %.1f each side / Total %.1f",
                    settings.widthBlocks, settings.distance,
                    settings.distance * 2.0f);
      const ImVec2 labelSize = ImGui::CalcTextSize(rangeLabel);
      const ImVec2 labelPosition = {
          centerScreen.x - labelSize.x / 2.0f,
          centerScreen.y - labelSize.y - 12.0f,
      };
      drawList->AddRectFilled(
          {labelPosition.x - 4.0f, labelPosition.y - 2.0f},
          {labelPosition.x + labelSize.x + 4.0f,
           labelPosition.y + labelSize.y + 2.0f},
          IM_COL32(25, 28, 36, 210), 3.0f);
      drawList->AddText(labelPosition, IM_COL32(255, 235, 135, 255),
                        rangeLabel);
    }
  }

  const bool hasSelectedFallingPlatform =
      selectedFallingPlatformX >= 0 && selectedFallingPlatformY >= 0 &&
      mapChipField->GetMapChipTypeByIndex(
          static_cast<uint32_t>(selectedFallingPlatformX),
          static_cast<uint32_t>(selectedFallingPlatformY)) ==
          MapChipType::FallingPlatform;
  if (hasSelectedFallingPlatform) {
    const uint32_t selectedX =
        static_cast<uint32_t>(selectedFallingPlatformX);
    const uint32_t selectedY =
        static_cast<uint32_t>(selectedFallingPlatformY);
    const FallingPlatformSettings settings =
        mapChipField->GetFallingPlatformSettings(selectedX, selectedY);
    Vector::Vector3 center =
        mapChipField->GetMapChipPositionByIndex(selectedX, selectedY);
    center.x += static_cast<float>(settings.widthBlocks - 1) *
                MapChipField::kBlockWidth / 2.0f;
    const Vector::Vector3 arrowEnd = {center.x, center.y - 6.0f, center.z};
    ImVec2 centerScreen;
    ImVec2 endScreen;
    if (projectToScreen(center, centerScreen) &&
        projectToScreen(arrowEnd, endScreen)) {
      constexpr ImU32 kFallColor = IM_COL32(255, 145, 55, 245);
      drawList->AddLine(centerScreen, endScreen, kFallColor, 3.0f);
      drawList->AddCircleFilled(endScreen, 6.0f, kFallColor);

      const float halfWidth =
          MapChipField::kBlockWidth *
          static_cast<float>(settings.widthBlocks) / 2.0f;
      const float halfHeight = MapChipField::kBlockHeight / 2.0f;
      ImVec2 corners[4];
      if (projectToScreen(
              {center.x - halfWidth, center.y + halfHeight, center.z},
              corners[0]) &&
          projectToScreen(
              {center.x + halfWidth, center.y + halfHeight, center.z},
              corners[1]) &&
          projectToScreen(
              {center.x + halfWidth, center.y - halfHeight, center.z},
              corners[2]) &&
          projectToScreen(
              {center.x - halfWidth, center.y - halfHeight, center.z},
              corners[3])) {
        drawList->AddQuadFilled(corners[0], corners[1], corners[2], corners[3],
                                IM_COL32(255, 145, 55, 55));
        drawList->AddQuad(corners[0], corners[1], corners[2], corners[3],
                          kFallColor, 2.0f);
      }

      char fallLabel[128] = {};
      std::snprintf(fallLabel, sizeof(fallLabel),
                    "Width %u / Fall after %.2fs / Speed %.1f",
                    settings.widthBlocks, settings.fallDelay,
                    settings.fallSpeed);
      const ImVec2 labelSize = ImGui::CalcTextSize(fallLabel);
      const ImVec2 labelPosition = {
          centerScreen.x - labelSize.x / 2.0f,
          centerScreen.y - labelSize.y - 12.0f,
      };
      drawList->AddRectFilled(
          {labelPosition.x - 4.0f, labelPosition.y - 2.0f},
          {labelPosition.x + labelSize.x + 4.0f,
           labelPosition.y + labelSize.y + 2.0f},
          IM_COL32(25, 28, 36, 210), 3.0f);
      drawList->AddText(labelPosition, IM_COL32(255, 190, 125, 255),
                        fallLabel);
    }
  }

  const ImVec2 mouse = ImGui::GetIO().MousePos;
  const bool mouseInsideGameView =
      mouse.x >= left && mouse.x < right && mouse.y >= top &&
      mouse.y < bottom;
  if (!mouseInsideGameView || !acceptsMouseInput) {
    drawList->PopClipRect();
    return;
  }

  // マウス座標をNDCへ変換し、Projectionの倍率からビュー空間の
  // Ray方向を作る。合成行列をInverse()するとこのエンジンの行列実装では
  // 誤差が大きくなるため、カメラ行列で方向だけをワールドへ変換する。
  const float ndcX = mouse.x / viewportWidth * 2.0f - 1.0f;
  const float ndcY = 1.0f - mouse.y / viewportHeight * 2.0f;
  const Matrix::Matrix4x4 &projection = camera->GetProjectionMatrix();
  if (std::abs(projection.m[0][0]) <= kRayEpsilon ||
      std::abs(projection.m[1][1]) <= kRayEpsilon) {
    drawList->PopClipRect();
    return;
  }
  const Vector::Vector3 viewDirection = {
      ndcX / projection.m[0][0],
      ndcY / projection.m[1][1],
      1.0f,
  };
  const Matrix::Matrix4x4 cameraMatrix = MakeAffineMatrix(
      {1.0f, 1.0f, 1.0f}, camera->GetRotate(), camera->GetTranslate());
  const Vector::Vector4 transformedDirection = TransformVector4(
      {viewDirection.x, viewDirection.y, viewDirection.z, 0.0f},
      cameraMatrix);
  const Vector::Vector3 rayDirection = {
      transformedDirection.x,
      transformedDirection.y,
      transformedDirection.z,
  };
  if (std::abs(rayDirection.z) <= kRayEpsilon) {
    drawList->PopClipRect();
    return;
  }

  // ステージはZ=0平面上にあるため、Rayとの交点tを求める。
  const Vector::Vector3 rayOrigin = camera->GetTranslate();
  const float intersectionDistance = -rayOrigin.z / rayDirection.z;
  if (intersectionDistance < 0.0f) {
    drawList->PopClipRect();
    return;
  }
  const Vector::Vector3 hitPosition = {
      rayOrigin.x + rayDirection.x * intersectionDistance,
      rayOrigin.y + rayDirection.y * intersectionDistance,
      0.0f,
  };
  const MapChipIndex hoveredIndex =
      mapChipField->GetMapChipIndexSetByPosition(hitPosition);
  constexpr uint32_t kInvalidIndex =
      (std::numeric_limits<uint32_t>::max)();
  if (hoveredIndex.x == kInvalidIndex || hoveredIndex.y == kInvalidIndex) {
    drawList->PopClipRect();
    return;
  }

  // Rayが指した1マスを半透明で強調する。
  const MapChipRect hoveredRect =
      mapChipField->GetRectByIndex(hoveredIndex.x, hoveredIndex.y);
  ImVec2 corners[4];
  const bool projected =
      projectToScreen({hoveredRect.left, hoveredRect.top, 0.0f}, corners[0]) &&
      projectToScreen({hoveredRect.right, hoveredRect.top, 0.0f}, corners[1]) &&
      projectToScreen({hoveredRect.right, hoveredRect.bottom, 0.0f}, corners[2]) &&
      projectToScreen({hoveredRect.left, hoveredRect.bottom, 0.0f}, corners[3]);
  if (projected) {
    drawList->AddQuadFilled(corners[0], corners[1], corners[2], corners[3],
                            IM_COL32(255, 220, 80, 80));
    drawList->AddQuad(corners[0], corners[1], corners[2], corners[3],
                      IM_COL32(255, 225, 90, 230), 2.0f);
  }

  const bool leftDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
  const bool rightDown = ImGui::IsMouseDown(ImGuiMouseButton_Right);
  if (leftDown || rightDown) {
    const MapChipType paintType =
        rightDown ? MapChipType::Blank
                  : static_cast<MapChipType>(selectedTileType);
    tileMapDirty |= PaintTile(hoveredIndex.x, hoveredIndex.y,
                              static_cast<int>(paintType));
  }
  drawList->PopClipRect();
#else
  (void)left;
  (void)top;
  (void)right;
  (void)bottom;
  (void)viewportWidth;
  (void)viewportHeight;
  (void)acceptsMouseInput;
#endif
}

void SceneEditor::DrawUI(const Vector::Vector3 &spawnPosition) {
#ifdef USE_IMGUI
  if (!visible) {
    return;
  }

  if (ImGui::BeginMainMenuBar()) {
    const bool editMode = mode == Mode::Edit;
    if (ImGui::Button(editMode ? "Play  [F2]" : "Stop  [F2]")) {
      SetMode(editMode ? Mode::Play : Mode::Edit);
    }
    ImGui::SameLine();
    ImGui::TextColored(editMode ? ImVec4(1.0f, 0.75f, 0.2f, 1.0f)
                                : ImVec4(0.3f, 1.0f, 0.4f, 1.0f),
                       editMode ? "EDIT MODE" : "PLAY MODE");
    ImGui::SameLine();
    if (ImGui::BeginMenu("File")) {
      ImGui::BeginDisabled(!editMode);
      if (ImGui::MenuItem("Save Scene", "Ctrl+S")) {
        SaveScene();
      }
      if (ImGui::MenuItem("Load Scene", "Ctrl+O")) {
        LoadScene();
      }
      ImGui::EndDisabled();
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Editor")) {
      ImGui::BeginDisabled(editMode);
      ImGui::MenuItem("Pause Game", nullptr, &pauseGame);
      ImGui::EndDisabled();
      ImGui::BeginDisabled(!editMode);
      if (ImGui::MenuItem("Refresh Assets")) {
        RefreshAssets();
      }
      ImGui::EndDisabled();
      ImGui::EndMenu();
    }
    ImGui::TextDisabled("  F1: Editor On/Off");
    if (editMode) {
      ImGui::SameLine();
      ImGui::TextDisabled(
          "  Game View: LMB Paint / RMB Erase / MMB Pan");
    }
    ImGui::EndMainMenuBar();
  }

  const ImGuiIO &io = ImGui::GetIO();
  if (mode == Mode::Edit && io.KeyCtrl &&
      ImGui::IsKeyPressed(ImGuiKey_S)) {
    SaveScene();
  }
  if (mode == Mode::Edit && io.KeyCtrl &&
      ImGui::IsKeyPressed(ImGuiKey_O)) {
    LoadScene();
  }

  const float editorTop = ImGui::GetFrameHeight();
  const float editorHeight = (std::max)(1.0f, io.DisplaySize.y - editorTop);
  const float leftWidth =
      (std::min)(240.0f, (std::max)(180.0f, io.DisplaySize.x * 0.20f));
  const float rightWidth =
      (std::min)(280.0f, (std::max)(220.0f, io.DisplaySize.x * 0.22f));
  const float gameWidth =
      (std::max)(1.0f, io.DisplaySize.x - leftWidth - rightWidth);
  const float desiredGameHeight = gameWidth * 9.0f / 16.0f;
  const float gameHeight =
      std::clamp(desiredGameHeight, editorHeight * 0.45f,
                 editorHeight * 0.68f);
  const float tileMapHeight = editorHeight - gameHeight;
  const float hierarchyHeight = editorHeight * 0.38f;
  constexpr ImGuiWindowFlags kPanelFlags = ImGuiWindowFlags_None;

  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);

  // ゲームは中央パネル内ではなくクライアント領域全体へ描画されている。
  // Ray Castingの入力範囲も見た目に合わせてメニューバー下全体にする。
  ImGui::SetNextWindowPos({0.0f, editorTop}, ImGuiCond_Always);
  ImGui::SetNextWindowSize({io.DisplaySize.x, editorHeight},
                           ImGuiCond_Always);
  ImGui::SetNextWindowBgAlpha(0.0f);
  ImGui::Begin("##GameViewFrame", nullptr,
               kPanelFlags | ImGuiWindowFlags_NoTitleBar |
                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                   ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  const ImVec2 gameViewMin = ImGui::GetWindowPos();
  const ImVec2 gameViewMax =
      {gameViewMin.x + ImGui::GetWindowWidth(),
       gameViewMin.y + ImGui::GetWindowHeight()};
  ImGui::SetCursorScreenPos(gameViewMin);
  ImGui::InvisibleButton("##GameViewCanvas",
                         {gameViewMax.x - gameViewMin.x,
                          gameViewMax.y - gameViewMin.y},
                         ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonRight |
                             ImGuiButtonFlags_MouseButtonMiddle);
  // Game Viewより後に描くエディターウィンドウが上にある場合は、
  // そちらが入力を受け取るので背面のステージを誤編集しない。
  const bool gameViewAcceptsMouse = ImGui::IsItemHovered();
  ImGui::GetWindowDrawList()->AddRect(
      gameViewMin, gameViewMax, IM_COL32(105, 110, 120, 255));
  ImGui::GetWindowDrawList()->AddText(
      {gameViewMin.x + 8.0f, gameViewMin.y + 6.0f},
      IM_COL32(210, 215, 225, 220), "GAME VIEW");
  ImGui::End();

  DrawGameViewTileEditor(gameViewMin.x, gameViewMin.y, gameViewMax.x,
                         gameViewMax.y, io.DisplaySize.x, io.DisplaySize.y,
                         gameViewAcceptsMouse);

  ImGui::SetNextWindowPos({0.0f, editorTop}, ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({leftWidth, hierarchyHeight},
                           ImGuiCond_FirstUseEver);
  ImGui::Begin("Hierarchy", nullptr, kPanelFlags);
  ImGui::TextDisabled("Scene Objects");
  for (int index = 0; index < static_cast<int>(sceneObjects.size()); ++index) {
    ImGui::PushID(index);
    if (ImGui::Selectable(sceneObjects[index].name.c_str(),
                          selectedSceneObject == index)) {
      selectedSceneObject = index;
      selectedObject = -1;
      selectedMovingPlatformX = -1;
      selectedMovingPlatformY = -1;
      selectedFallingPlatformX = -1;
      selectedFallingPlatformY = -1;
    }
    ImGui::PopID();
  }
  ImGui::Separator();
  ImGui::TextDisabled("Placed Objects");
  for (int index = 0; index < static_cast<int>(objects.size()); ++index) {
    ImGui::PushID(index);
    if (ImGui::Selectable(objects[index].name.c_str(),
                          selectedObject == index)) {
      selectedObject = index;
      selectedSceneObject = -1;
      selectedMovingPlatformX = -1;
      selectedMovingPlatformY = -1;
      selectedFallingPlatformX = -1;
      selectedFallingPlatformY = -1;
    }
    ImGui::PopID();
  }
  ImGui::End();

  ImGui::SetNextWindowPos({leftWidth, editorTop + gameHeight},
                          ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({gameWidth, tileMapHeight},
                           ImGuiCond_FirstUseEver);
  if (ImGui::Begin("Tile Map", nullptr, kPanelFlags)) {
    DrawTileMapEditor();
  }
  ImGui::End();

  ImGui::SetNextWindowPos({0.0f, editorTop + hierarchyHeight},
                          ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({leftWidth, editorHeight - hierarchyHeight},
                           ImGuiCond_FirstUseEver);
  ImGui::Begin("Assets", nullptr, kPanelFlags);
  ImGui::BeginDisabled(mode != Mode::Edit);
  static char assetFilter[128] = {};
  ImGui::InputTextWithHint("##AssetFilter", "Search models...", assetFilter,
                           sizeof(assetFilter));
  ImGui::SameLine();
  if (ImGui::Button("Refresh")) {
    RefreshAssets();
  }

  const std::string filter = assetFilter;
  for (int index = 0; index < static_cast<int>(assets.size()); ++index) {
    if (!filter.empty() && assets[index].find(filter) == std::string::npos) {
      continue;
    }
    if (ImGui::Selectable(assets[index].c_str(), selectedAsset == index)) {
      selectedAsset = index;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
      AddObject(assets[index], "", spawnPosition, {0.0f, 0.0f, 0.0f},
                {1.0f, 1.0f, 1.0f});
    }
  }
  ImGui::Separator();
  if (selectedAsset >= 0 && selectedAsset < static_cast<int>(assets.size()) &&
      ImGui::Button("Add Selected Model")) {
    AddObject(assets[selectedAsset], "", spawnPosition, {0.0f, 0.0f, 0.0f},
              {1.0f, 1.0f, 1.0f});
  }
  ImGui::EndDisabled();
  ImGui::TextWrapped("%s", status.c_str());
  ImGui::End();

  ImGui::SetNextWindowPos({leftWidth + gameWidth, editorTop},
                          ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize({rightWidth, editorHeight},
                           ImGuiCond_FirstUseEver);
  ImGui::Begin("Inspector", nullptr, kPanelFlags);
  int objectToDelete = -1;
  int objectToDuplicate = -1;
  const bool hasSelectedMovingPlatform =
      selectedMovingPlatformX >= 0 && selectedMovingPlatformY >= 0 &&
      mapChipField &&
      mapChipField->GetMapChipTypeByIndex(
          static_cast<uint32_t>(selectedMovingPlatformX),
          static_cast<uint32_t>(selectedMovingPlatformY)) ==
          MapChipType::MovingPlatform;
  const bool hasSelectedFallingPlatform =
      selectedFallingPlatformX >= 0 && selectedFallingPlatformY >= 0 &&
      mapChipField &&
      mapChipField->GetMapChipTypeByIndex(
          static_cast<uint32_t>(selectedFallingPlatformX),
          static_cast<uint32_t>(selectedFallingPlatformY)) ==
          MapChipType::FallingPlatform;
  if (hasSelectedFallingPlatform) {
    ImGui::Text("Falling Floor (%d, %d)", selectedFallingPlatformX,
                selectedFallingPlatformY);
    ImGui::TextDisabled("Saved in editor_scene.json");
    ImGui::Separator();
    ImGui::BeginDisabled(mode != Mode::Edit);
    FallingPlatformSettings settings =
        mapChipField->GetFallingPlatformSettings(
            static_cast<uint32_t>(selectedFallingPlatformX),
            static_cast<uint32_t>(selectedFallingPlatformY));
    bool settingsChanged = false;
    int widthBlocks = static_cast<int>(settings.widthBlocks);
    const int maxWidthBlocks =
        static_cast<int>(mapChipField->GetNumBlockHorizontal()) -
        selectedFallingPlatformX;
    if (ImGui::DragInt("Width (Blocks)", &widthBlocks, 1.0f, 1,
                       maxWidthBlocks)) {
      settings.widthBlocks = static_cast<uint32_t>(widthBlocks);
      settingsChanged = true;
    }
    settingsChanged |= ImGui::DragFloat("Fall Delay", &settings.fallDelay,
                                        0.05f, 0.0f, 10.0f, "%.2f sec");
    settingsChanged |= ImGui::DragFloat("Fall Speed", &settings.fallSpeed,
                                        0.25f, 0.0f, 50.0f, "%.1f");
    settingsChanged |= ImGui::Checkbox("Respawn", &settings.respawn);
    ImGui::BeginDisabled(!settings.respawn);
    settingsChanged |= ImGui::DragFloat(
        "Respawn Delay", &settings.respawnDelay, 0.05f, 0.0f, 20.0f,
        "%.2f sec");
    ImGui::EndDisabled();
    if (settingsChanged) {
      mapChipField->SetFallingPlatformSettings(
          static_cast<uint32_t>(selectedFallingPlatformX),
          static_cast<uint32_t>(selectedFallingPlatformY), settings);
      if (onMapChanged) {
        onMapChanged();
      }
      status = "Falling floor settings changed (save with Ctrl+S)";
    }
    ImGui::EndDisabled();
  } else if (hasSelectedMovingPlatform) {
    ImGui::Text("Moving Floor (%d, %d)", selectedMovingPlatformX,
                selectedMovingPlatformY);
    ImGui::TextDisabled("Saved in editor_scene.json");
    ImGui::Separator();
    ImGui::BeginDisabled(mode != Mode::Edit);
    MovingPlatformSettings settings =
        mapChipField->GetMovingPlatformSettings(
            static_cast<uint32_t>(selectedMovingPlatformX),
            static_cast<uint32_t>(selectedMovingPlatformY));
    int directionMode = std::abs(settings.direction.y) >
                                std::abs(settings.direction.x)
                            ? 1
                            : 0;
    bool settingsChanged = false;
    ImGui::TextUnformatted("Direction");
    settingsChanged |= ImGui::RadioButton("Horizontal", &directionMode, 0);
    ImGui::SameLine();
    settingsChanged |= ImGui::RadioButton("Vertical", &directionMode, 1);
    settings.direction =
        directionMode == 0 ? Vector::Vector2{1.0f, 0.0f}
                           : Vector::Vector2{0.0f, 1.0f};
    settingsChanged |=
        ImGui::DragFloat("Move Distance", &settings.distance, 0.1f, 0.0f,
                         100.0f, "%.1f");
    settingsChanged |= ImGui::DragFloat("Speed", &settings.speed, 0.05f,
                                        0.0f, 10.0f, "%.2f");
    int widthBlocks = static_cast<int>(settings.widthBlocks);
    const int maxWidthBlocks =
        static_cast<int>(mapChipField->GetNumBlockHorizontal()) -
        selectedMovingPlatformX;
    if (ImGui::DragInt("Width (Blocks)", &widthBlocks, 1.0f, 1,
                       maxWidthBlocks)) {
      settings.widthBlocks = static_cast<uint32_t>(widthBlocks);
      settingsChanged = true;
    }
    if (settingsChanged) {
      mapChipField->SetMovingPlatformSettings(
          static_cast<uint32_t>(selectedMovingPlatformX),
          static_cast<uint32_t>(selectedMovingPlatformY), settings);
      if (onMapChanged) {
        onMapChanged();
      }
      status = "Moving floor settings changed (save with Ctrl+S)";
    }
    ImGui::EndDisabled();
  } else if (selectedSceneObject >= 0 &&
      selectedSceneObject < static_cast<int>(sceneObjects.size())) {
    SceneObject &selected = sceneObjects[selectedSceneObject];
    ImGui::Text("%s", selected.name.c_str());
    ImGui::TextDisabled("Existing game object");
    ImGui::Separator();
    ImGui::BeginDisabled(mode != Mode::Edit);
    Vector::Vector3 position = selected.getPosition();
    if (ImGui::DragFloat3("Position", &position.x, 0.1f)) {
      selected.setPosition(position);
    }
    ImGui::EndDisabled();
  } else if (selectedObject >= 0 &&
             selectedObject < static_cast<int>(objects.size())) {
    EditorObject &selected = objects[selectedObject];
    ImGui::BeginDisabled(mode != Mode::Edit);
    char nameBuffer[128] = {};
    strncpy_s(nameBuffer, sizeof(nameBuffer), selected.name.c_str(), _TRUNCATE);
    if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer))) {
      selected.name = nameBuffer;
    }
    ImGui::TextWrapped("Model: %s", selected.modelPath.c_str());
    ImGui::Separator();

    Vector::Vector3 translate = selected.object->GetTranslate();
    Vector::Vector3 rotate = selected.object->GetRotate();
    Vector::Vector3 scale = selected.object->GetScale();
    float rotationDegrees[3] = {rotate.x * kRadiansToDegrees,
                                rotate.y * kRadiansToDegrees,
                                rotate.z * kRadiansToDegrees};
    bool changed = ImGui::DragFloat3("Position", &translate.x, 0.1f);
    if (ImGui::DragFloat3("Rotation", rotationDegrees, 1.0f)) {
      rotate = {rotationDegrees[0] * kDegreesToRadians,
                rotationDegrees[1] * kDegreesToRadians,
                rotationDegrees[2] * kDegreesToRadians};
      changed = true;
    }
    changed |= ImGui::DragFloat3("Scale", &scale.x, 0.01f, 0.01f, 100.0f);
    if (changed) {
      selected.object->SetTranslate(translate);
      selected.object->SetRotate(rotate);
      selected.object->SetScale(scale);
    }

    if (ImGui::Button("Duplicate")) {
      objectToDuplicate = selectedObject;
    }
    ImGui::SameLine();
    if (ImGui::Button("Delete")) {
      objectToDelete = selectedObject;
    }
    ImGui::EndDisabled();
  } else {
    ImGui::TextDisabled("Select an object in Hierarchy");
  }
  ImGui::End();
  ImGui::PopStyleVar(2);

  if (objectToDuplicate >= 0) {
    const EditorObject &source = objects[objectToDuplicate];
    AddObject(source.modelPath, source.name + " Copy",
              source.object->GetTranslate(), source.object->GetRotate(),
              source.object->GetScale());
  }
  if (objectToDelete >= 0) {
    objects.erase(objects.begin() + objectToDelete);
    selectedObject =
        objects.empty()
            ? -1
            : std::min(objectToDelete, static_cast<int>(objects.size()) - 1);
    status = "Object deleted";
  }

  // ゲーム画面とTile Mapウィンドウのどちらで編集しても、マウスを
  // 離した時点で一度だけゲーム内オブジェクトを再生成する。
  if (tileMapDirty && !ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
      !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
    tileMapDirty = false;
    if (onMapChanged) {
      onMapChanged();
    }
    status = "Tile map changed (save with Ctrl+S)";
  }
#else
  (void)spawnPosition;
#endif
}
