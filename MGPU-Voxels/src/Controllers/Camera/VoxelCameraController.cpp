#include "VoxelCameraController.h"
#include "d3dApp.h"
#include "GameObject.h"
#include "Transform.h"
#include <algorithm>
#include <cmath>

namespace {
    constexpr float DegreesPerCount = .09f;
    constexpr float MaxPitch = 89.f;
    constexpr float SpeedResponse = .055f;
}

void VoxelLookInput::Push(Mousepad& mouse, const RAWINPUT& input) {
    // Test the button at packet time. A later press in the same frame
    // must not turn earlier cursor movement into a camera rotation.
    if (!mouse.IsRightDown() || input.header.dwType!=RIM_TYPEMOUSE) return;
    const auto& packet=input.data.mouse;
    int x=packet.lLastX, y=packet.lLastY;
    if (packet.usFlags & MOUSE_MOVE_ABSOLUTE) {
        const bool desktop=(packet.usFlags & MOUSE_VIRTUAL_DESKTOP)!=0;
        const Position point{input.header.hDevice,
            MulDiv(x,GetSystemMetrics(desktop ? SM_CXVIRTUALSCREEN : SM_CXSCREEN),65535),
            MulDiv(y,GetSystemMetrics(desktop ? SM_CYVIRTUALSCREEN : SM_CYSCREEN),65535)};
        const auto previous=last_;
        last_=point;
        if (!previous || previous->device!=point.device) return;
        x=point.x-previous->x;
        y=point.y-previous->y;
    } else Reset();
    // Reject a single discontinuous packet, without limiting a normal swipe
    // composed of many small deltas, even on a slow frame.
    if (x < -512 || x > 512 || y < -512 || y > 512) return;
    if (x || y) mouse.OnMouseMoveRaw(x,y);
}

Vector3 VoxelCameraController::Upright(Vector3 a) {
    // Old saves can contain multiple full turns or an upside-down camera.
    // Keep its viewing direction while putting the horizon right side up.
    a.x=std::remainder(a.x,360.f);
    if (std::abs(a.x)>90.f) {
        a.x=std::copysign(180.f,a.x)-a.x;
        a.y+=180.f;
    }
    return {std::clamp(a.x,-MaxPitch,MaxPitch),std::remainder(a.y,360.f),0.f};
}

void VoxelCameraController::Update() {
    auto& app=Common::D3DApp::GetApp();
    ApplyInput(*gameObject->GetTransform(),*app.GetKeyboard(),*app.GetMouse(),app.GetTimer()->DeltaTime());
}

void VoxelCameraController::ApplyInput(Transform& tr, KeyboardDevice& keyboard, Mousepad& mouse, float seconds) {
    while (!keyboard.CharBufferIsEmpty()) keyboard.ReadChar();
    while (!keyboard.KeyBufferIsEmpty()) keyboard.ReadKey();

    // Raw deltas already cover the time between input events. Multiplying
    // by frame time again magnifies every small movement during a hitch.
    float dx=0,dy=0;
    while (!mouse.EventBufferIsEmpty()) {
        const auto event=mouse.ReadEvent();
        switch (event.GetType()) {
        case MouseEvent::WheelUp: moveSpeed_=std::min(500.f,moveSpeed_*1.25f); break;
        case MouseEvent::WheelDown: moveSpeed_=std::max(.1f,moveSpeed_/1.25f); break;
        case MouseEvent::RAW_MOVE:
            dx+=float(event.GetPosX());
            dy+=float(event.GetPosY());
            break;
        default: break;
        }
    }
    if (dx || dy) {
        auto angles=tr.GetEulerAngels();
        angles.x=std::clamp(angles.x-dy*DegreesPerCount,-MaxPitch,MaxPitch);
        angles.y=std::remainder(angles.y+dx*DegreesPerCount,360.f);
        tr.SetEulerRotate(angles);
        // Transform normally runs before the controller. Refresh its cached
        // basis before using it for movement and the current frame's view.
        tr.Update();
    }

    const auto axis=[&](unsigned char positive,unsigned char negative) {
        return float(keyboard.KeyIsPressed(positive))-float(keyboard.KeyIsPressed(negative));
    };
    const Vector3 input{axis('D','A'),axis(VK_SPACE,'Z'),axis('W','S')};
    if (input.LengthSquared()==0.f) {
        speed_=0.f;
        return;
    }
    const float dt=std::clamp(seconds,0.f,.05f);
    const float target=moveSpeed_*(keyboard.KeyIsPressed(VK_SHIFT) ? 4.f : 1.f);
    // Integrate an exponential speed ramp exactly, with no coast on release.
    const float change=(target-speed_)*(1.f-std::exp(-dt/SpeedResponse));
    const float distance=target*dt-change*SpeedResponse;
    speed_+=change;
    Vector3 direction=tr.GetRightVector()*input.x+Vector3::Up*input.y+tr.GetForwardVector()*input.z;
    direction.Normalize();
    tr.AdjustPosition(direction*distance);
}
