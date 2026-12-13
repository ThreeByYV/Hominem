#pragma once
#include "Hominem/Renderer/Frame/RenderSettings.h"

namespace Hominem {

/// God rays: a thin uniform medium lit by the sun, ray marched through the shadow map
struct VolumetricFogSettings
{
	bool  enabled     = false;
	float density     = 0.05f; // sigma_t: everything that removes light from a beam, per metre
	float albedo      = 0.9f;  // share of the removed light that scatters instead of absorbing
	float anisotropy  = 0.6f;  // Henyey-Greenstein g: 0 = even, toward 1 = forward glow toward the sun
	float intensity   = 1.0f;  // artistic multiplier on the scattered light
	float maxDistance = 30.f;  // the march stops here even if no surface is hit
	int   steps       = 32;
};

struct PostProcessSettings
{
	bool  bloomEnabled       = false;
	bool  toneMappingEnabled = false;
	float bloomStrength      = 1.0f;
	float bloomThreshold     = 0.8f;
	float renderScale        = RenderSettings::RecommendedRenderScale;;
	bool  debugLights        = false;
	float bottomBarFraction  = 0.f;
	VolumetricFogSettings fog;
};

} // namespace Hominem
