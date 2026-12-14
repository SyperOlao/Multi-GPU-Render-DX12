//
// Created by SyperOlao on 15.12.2026.
//
#pragma once
#ifndef MGPU_VOXELS_VOXELCAMERACONTROLLER_H
#define MGPU_VOXELS_VOXELCAMERACONTROLLER_H
#include "Component.h"

class VoxelCameraController: public Component {
private:
    float moveSpeed = 15.0f;
    float mouseSensitivity = 100.0f;

    static constexpr float minSpeed = 0.1f;
    static constexpr float maxSpeed = 500.0f;
    static constexpr float scrollMultiplier = 1.25f;
    static constexpr float shiftMultiplier = 10.0f;
public:
    void Update() override;
};


#endif //MGPU_VOXELS_VOXELCAMERACONTROLLER_H
