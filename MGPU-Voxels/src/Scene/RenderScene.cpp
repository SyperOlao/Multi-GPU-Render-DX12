//
// Created by SyperOlao on 15.12.2026.
//

#include "RenderScene.h"
#include <stdexcept>

namespace Common {
    void RenderScene::AddDirectionalLight(const LightData& light, bool castsShadow) {
        constexpr std::size_t maxDirectionalLights = 3;
        if (directionalLights.size() >= maxDirectionalLights) {
            throw std::logic_error("The demo shader supports three directional lights");
        }
        if (castsShadow) {
            directionalLights.insert(directionalLights.begin(), light);
            hasShadowLight = true;
        } else {
            directionalLights.push_back(light);
        }
    }
}
