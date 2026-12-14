//
// Created by SyperOlao on 15.12.2026.
//

#include "VoxelCameraController.h"
#include "d3dApp.h"
#include "GameObject.h"
#include "Transform.h"

#include <algorithm>
void VoxelCameraController::Update() {
    auto& app = Common::D3DApp::GetApp();

    auto keyboard = app.GetKeyboard();
    auto mouse = app.GetMouse();
    auto tr = gameObject->GetTransform();

    const float dt = app.GetTimer()->DeltaTime();

    while (!keyboard->CharBufferIsEmpty())
        keyboard->ReadChar();

    while (!keyboard->KeyBufferIsEmpty())
        keyboard->ReadKey();

    while (!mouse->EventBufferIsEmpty()) {
        const auto event = mouse->ReadEvent();

        switch (event.GetType()) {
            case MouseEvent::WheelUp:
                moveSpeed *= scrollMultiplier;
                break;

            case MouseEvent::WheelDown:
                moveSpeed /= scrollMultiplier;
                break;

            case MouseEvent::RAW_MOVE:
                if (mouse->IsRightDown()) {
                    tr->AdjustEulerRotation(
                        -event.GetPosY() * dt * mouseSensitivity,
                        event.GetPosX() * dt * mouseSensitivity,
                        0
                    );
                }
                break;

            default:
                break;
        }

        moveSpeed = std::clamp(moveSpeed, minSpeed, maxSpeed);
    }

    float speed = moveSpeed;

    if (keyboard->KeyIsPressed(VK_SHIFT))
        speed *= shiftMultiplier;

    const float distance = speed * dt;

    if (keyboard->KeyIsPressed('W'))
        tr->AdjustPosition(tr->GetForwardVector() * distance);

    if (keyboard->KeyIsPressed('S'))
        tr->AdjustPosition(tr->GetBackwardVector() * distance);

    if (keyboard->KeyIsPressed('A'))
        tr->AdjustPosition(tr->GetLeftVector() * distance);

    if (keyboard->KeyIsPressed('D'))
        tr->AdjustPosition(tr->GetRightVector() * distance);

    if (keyboard->KeyIsPressed(VK_SPACE))
        tr->AdjustPosition(tr->GetUpVector() * distance);

    if (keyboard->KeyIsPressed('Z'))
        tr->AdjustPosition(tr->GetDownVector() * distance);
}