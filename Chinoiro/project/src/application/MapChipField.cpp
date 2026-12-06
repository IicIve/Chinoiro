#include "MapChipField.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <string_view>

namespace {

uint64_t MakeTileKey(uint32_t x, uint32_t y) {
  return (static_cast<uint64_t>(y) << 32) | static_cast<uint64_t>(x);
}

uint32_t GetKeyX(uint64_t key) {
  return static_cast<uint32_t>(key & 0xffffffffu);
}

uint32_t GetKeyY(uint64_t key) {
  return static_cast<uint32_t>(key >> 32);
}

MapChipType ParseMapChip(std::string_view value) {
  if (value == "1") {
    return MapChipType::Block;
  }
  if (value == "2") {
    return MapChipType::Goal;
  }
  if (value == "3") {
    return MapChipType::MovingPlatform;
  }
  if (value == "4") {
    return MapChipType::Hole;
  }
  if (value == "5") {
    return MapChipType::Needle;
  }
  if (value == "6") {
    return MapChipType::FallingPlatform;
  }
  return MapChipType::Blank;
}

int ToMapChipValue(MapChipType type) {
  switch (type) {
  case MapChipType::Block:
    return 1;
  case MapChipType::Goal:
    return 2;
  case MapChipType::MovingPlatform:
    return 3;
  case MapChipType::Hole:
    return 4;
  case MapChipType::Needle:
    return 5;
  case MapChipType::FallingPlatform:
    return 6;
  case MapChipType::Blank:
  default:
    return 0;
  }
}

} // namespace

MapChipField::MapChipField() {
  ResetMapChipData(kDefaultNumBlockHorizontal, kDefaultNumBlockVertical);
}

void MapChipField::ResetMapChipData(uint32_t horizontal, uint32_t vertical) {
  numBlockHorizontal = horizontal;
  numBlockVertical = vertical;
  mapChipData.assign(numBlockVertical,
                     std::vector<MapChipType>(numBlockHorizontal,
                                              MapChipType::Blank));
  movingPlatformSettings.clear();
  fallingPlatformSettings.clear();
}

void MapChipField::LoadMapChipCsv(const std::string &filePath) {
  std::ifstream file(filePath);
  assert(file.is_open());

  std::vector<std::vector<MapChipType>> loadedRows;
  std::string line;
  uint32_t loadedWidth = 0;
  while (std::getline(file, line) &&
         loadedRows.size() < kMaxNumBlockVertical) {
    if (line.empty()) {
      continue;
    }
    std::istringstream lineStream(line);
    std::vector<MapChipType> row;
    while (row.size() < kMaxNumBlockHorizontal) {
      std::string value;
      if (!std::getline(lineStream, value, ',')) {
        break;
      }
      row.push_back(ParseMapChip(value));
    }
    if (!row.empty()) {
      loadedWidth = (std::max)(loadedWidth,
                               static_cast<uint32_t>(row.size()));
      loadedRows.emplace_back(std::move(row));
    }
  }

  if (loadedRows.empty() || loadedWidth == 0) {
    ResetMapChipData(kDefaultNumBlockHorizontal,
                     kDefaultNumBlockVertical);
    return;
  }

  ResetMapChipData(loadedWidth,
                   static_cast<uint32_t>(loadedRows.size()));
  for (uint32_t y = 0; y < numBlockVertical; ++y) {
    std::copy(loadedRows[y].begin(), loadedRows[y].end(),
              mapChipData[y].begin());
    for (uint32_t x = 0; x < loadedRows[y].size(); ++x) {
      if (mapChipData[y][x] == MapChipType::MovingPlatform) {
        movingPlatformSettings.try_emplace(MakeTileKey(x, y));
      } else if (mapChipData[y][x] == MapChipType::FallingPlatform) {
        fallingPlatformSettings.try_emplace(MakeTileKey(x, y));
      }
    }
  }
}

bool MapChipField::SaveMapChipCsv(const std::string &filePath) const {
  std::ofstream file(filePath);
  if (!file) {
    return false;
  }

  for (uint32_t y = 0; y < numBlockVertical; ++y) {
    for (uint32_t x = 0; x < numBlockHorizontal; ++x) {
      if (x > 0) {
        file << ',';
      }
      file << ToMapChipValue(GetMapChipTypeByIndex(x, y));
    }
    file << '\n';
  }
  return static_cast<bool>(file);
}

bool MapChipField::Resize(uint32_t newHorizontal, uint32_t newVertical) {
  newHorizontal = std::clamp(newHorizontal, 1u, kMaxNumBlockHorizontal);
  newVertical = std::clamp(newVertical, 1u, kMaxNumBlockVertical);
  if (newHorizontal == numBlockHorizontal && newVertical == numBlockVertical) {
    return false;
  }

  std::vector<std::vector<MapChipType>> resized(
      newVertical,
      std::vector<MapChipType>(newHorizontal, MapChipType::Blank));
  const uint32_t copyWidth = (std::min)(numBlockHorizontal, newHorizontal);
  const uint32_t copyHeight = (std::min)(numBlockVertical, newVertical);
  const uint32_t oldTop = numBlockVertical - copyHeight;
  const uint32_t newTop = newVertical - copyHeight;
  for (uint32_t row = 0; row < copyHeight; ++row) {
    std::copy_n(mapChipData[oldTop + row].begin(), copyWidth,
                resized[newTop + row].begin());
  }

  std::map<uint64_t, MovingPlatformSettings> resizedSettings;
  for (const auto &[key, settings] : movingPlatformSettings) {
    const uint32_t oldX = GetKeyX(key);
    const uint32_t oldY = GetKeyY(key);
    if (oldX >= copyWidth || oldY < oldTop ||
        oldY >= oldTop + copyHeight) {
      continue;
    }
    const uint32_t newY = newTop + (oldY - oldTop);
    MovingPlatformSettings resizedSetting = settings;
    resizedSetting.widthBlocks =
        (std::min)(resizedSetting.widthBlocks, newHorizontal - oldX);
    resizedSettings.emplace(MakeTileKey(oldX, newY), resizedSetting);
  }
  std::map<uint64_t, FallingPlatformSettings> resizedFallingSettings;
  for (const auto &[key, settings] : fallingPlatformSettings) {
    const uint32_t oldX = GetKeyX(key);
    const uint32_t oldY = GetKeyY(key);
    if (oldX >= copyWidth || oldY < oldTop ||
        oldY >= oldTop + copyHeight) {
      continue;
    }
    const uint32_t newY = newTop + (oldY - oldTop);
    FallingPlatformSettings resizedSetting = settings;
    resizedSetting.widthBlocks =
        (std::min)(resizedSetting.widthBlocks, newHorizontal - oldX);
    resizedFallingSettings.emplace(MakeTileKey(oldX, newY), resizedSetting);
  }

  mapChipData = std::move(resized);
  movingPlatformSettings = std::move(resizedSettings);
  fallingPlatformSettings = std::move(resizedFallingSettings);
  numBlockHorizontal = newHorizontal;
  numBlockVertical = newVertical;
  return true;
}

bool MapChipField::SetMapChipTypeByIndex(uint32_t xIndex, uint32_t yIndex,
                                         MapChipType type) {
  if (xIndex >= numBlockHorizontal || yIndex >= numBlockVertical) {
    return false;
  }
  if (mapChipData[yIndex][xIndex] == type) {
    if (type == MapChipType::MovingPlatform) {
      movingPlatformSettings.try_emplace(MakeTileKey(xIndex, yIndex));
    } else if (type == MapChipType::FallingPlatform) {
      fallingPlatformSettings.try_emplace(MakeTileKey(xIndex, yIndex));
    }
    return false;
  }
  mapChipData[yIndex][xIndex] = type;
  const uint64_t key = MakeTileKey(xIndex, yIndex);
  if (type == MapChipType::MovingPlatform) {
    movingPlatformSettings.try_emplace(key);
  } else {
    movingPlatformSettings.erase(key);
  }
  if (type == MapChipType::FallingPlatform) {
    fallingPlatformSettings.try_emplace(key);
  } else {
    fallingPlatformSettings.erase(key);
  }
  return true;
}

MovingPlatformSettings
MapChipField::GetMovingPlatformSettings(uint32_t xIndex,
                                        uint32_t yIndex) const {
  const auto found = movingPlatformSettings.find(MakeTileKey(xIndex, yIndex));
  return found != movingPlatformSettings.end() ? found->second
                                                : MovingPlatformSettings{};
}

bool MapChipField::SetMovingPlatformSettings(
    uint32_t xIndex, uint32_t yIndex,
    const MovingPlatformSettings &settings) {
  if (xIndex >= numBlockHorizontal || yIndex >= numBlockVertical ||
      GetMapChipTypeByIndex(xIndex, yIndex) != MapChipType::MovingPlatform) {
    return false;
  }
  MovingPlatformSettings sanitized = settings;
  const float directionLength =
      std::sqrt(sanitized.direction.x * sanitized.direction.x +
                sanitized.direction.y * sanitized.direction.y);
  if (directionLength > 0.00001f) {
    sanitized.direction.x /= directionLength;
    sanitized.direction.y /= directionLength;
  } else {
    sanitized.direction = {1.0f, 0.0f};
  }
  sanitized.distance = (std::max)(0.0f, sanitized.distance);
  sanitized.speed = (std::max)(0.0f, sanitized.speed);
  sanitized.widthBlocks =
      std::clamp(sanitized.widthBlocks, 1u, numBlockHorizontal - xIndex);
  movingPlatformSettings[MakeTileKey(xIndex, yIndex)] = sanitized;
  return true;
}

FallingPlatformSettings
MapChipField::GetFallingPlatformSettings(uint32_t xIndex,
                                         uint32_t yIndex) const {
  const auto found = fallingPlatformSettings.find(MakeTileKey(xIndex, yIndex));
  return found != fallingPlatformSettings.end() ? found->second
                                                 : FallingPlatformSettings{};
}

bool MapChipField::SetFallingPlatformSettings(
    uint32_t xIndex, uint32_t yIndex,
    const FallingPlatformSettings &settings) {
  if (xIndex >= numBlockHorizontal || yIndex >= numBlockVertical ||
      GetMapChipTypeByIndex(xIndex, yIndex) != MapChipType::FallingPlatform) {
    return false;
  }
  FallingPlatformSettings sanitized = settings;
  sanitized.fallDelay = (std::max)(0.0f, sanitized.fallDelay);
  sanitized.fallSpeed = (std::max)(0.0f, sanitized.fallSpeed);
  sanitized.respawnDelay = (std::max)(0.0f, sanitized.respawnDelay);
  sanitized.widthBlocks =
      std::clamp(sanitized.widthBlocks, 1u, numBlockHorizontal - xIndex);
  fallingPlatformSettings[MakeTileKey(xIndex, yIndex)] = sanitized;
  return true;
}

MapChipType MapChipField::GetMapChipTypeByIndex(uint32_t xIndex,
                                                uint32_t yIndex) const {
  if (xIndex >= numBlockHorizontal || yIndex >= numBlockVertical) {
    return MapChipType::Blank;
  }
  return mapChipData[yIndex][xIndex];
}

Vector::Vector3
MapChipField::GetMapChipPositionByIndex(uint32_t xIndex,
                                        uint32_t yIndex) const {
  xIndex = (std::min)(xIndex, numBlockHorizontal - 1);
  yIndex = (std::min)(yIndex, numBlockVertical - 1);
  return {kBlockWidth * static_cast<float>(xIndex),
          kBlockHeight * static_cast<float>(numBlockVertical - 1 - yIndex),
          0.0f};
}

MapChipIndex MapChipField::GetMapChipIndexSetByPosition(
    const Vector::Vector3 &position) const {
  constexpr uint32_t kInvalidIndex = std::numeric_limits<uint32_t>::max();
  const MapChipRect mapRect = GetMapRect();

  if (position.x < mapRect.left || position.x >= mapRect.right ||
      position.y < mapRect.bottom || position.y >= mapRect.top) {
    return {kInvalidIndex, kInvalidIndex};
  }

  return {
      static_cast<uint32_t>((position.x - mapRect.left) / kBlockWidth),
      static_cast<uint32_t>((mapRect.top - position.y) / kBlockHeight),
  };
}

MapChipRect MapChipField::GetRectByIndex(uint32_t xIndex,
                                         uint32_t yIndex) const {
  const Vector::Vector3 center =
      GetMapChipPositionByIndex(xIndex, yIndex);
  return {
      center.x - kBlockWidth / 2.0f,
      center.x + kBlockWidth / 2.0f,
      center.y - kBlockHeight / 2.0f,
      center.y + kBlockHeight / 2.0f,
  };
}

MapChipRect MapChipField::GetMapRect() const {
  return {
      -kBlockWidth / 2.0f,
      kBlockWidth * static_cast<float>(numBlockHorizontal - 1) +
          kBlockWidth / 2.0f,
      -kBlockHeight / 2.0f,
      kBlockHeight * static_cast<float>(numBlockVertical - 1) +
          kBlockHeight / 2.0f,
  };
}
