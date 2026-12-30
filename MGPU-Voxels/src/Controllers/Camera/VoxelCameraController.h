#pragma once
#include "Component.h"
#include <optional>

class Transform;
class KeyboardDevice;
class Mousepad;

// Keep absolute pointer history local to a single right-button drag.
class VoxelLookInput {
public:
    void Reset() { last_.reset(); }
    void Push(Mousepad& mouse, const RAWINPUT& input);

private:
    struct Position { HANDLE device; int x, y; };
    std::optional<Position> last_;
};

class VoxelCameraController : public Component {
public:
    void Update() override;
    void ApplyInput(Transform& tr, KeyboardDevice& keyboard, Mousepad& mouse, float seconds);
    static DirectX::SimpleMath::Vector3 Upright(DirectX::SimpleMath::Vector3 angles);

private:
    float moveSpeed_ = 15.f;
    float speed_ = 0.f;
};
