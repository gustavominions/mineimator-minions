#pragma once

#include "Render/MaterialGraphJson.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <vector>

namespace CppProject::MaterialGraph
{
	struct MaterialPresetEntry
	{
		const char* id;
		const char* name;
		const char* category;
		const char* description;
		const char* graphJson;
	};

	inline const std::vector<MaterialPresetEntry>& BuiltinMaterialPresets()
	{
		static const std::vector<MaterialPresetEntry> presets{
			{
				"brushed_metal", "Brushed Metal", "metals",
				"Cool brushed steel with high metallic and medium-low roughness.",
				R"({"version":1,"nodes":[{"id":1,"op":"color","value":[0.74,0.78,0.82]},{"id":2,"op":"scalar","value":0.28},{"id":3,"op":"scalar","value":0.92}],"outputs":{"tint":1,"roughness":2,"metallic":3}})"
			},
			{
				"warm_gold", "Warm Gold", "metals",
				"Polished warm gold metal with high reflectivity.",
				R"({"version":1,"nodes":[{"id":1,"op":"color","value":[0.95,0.76,0.32]},{"id":2,"op":"scalar","value":0.22},{"id":3,"op":"scalar","value":0.95}],"outputs":{"tint":1,"roughness":2,"metallic":3}})"
			},
			{
				"rough_stone", "Procedural Rough Stone", "natural",
				"Procedural FBM noise driving micro-roughness variation on neutral stone.",
				R"({"version":10,"nodes":[{"id":1,"op":"color","value":[0.52,0.53,0.55]},{"id":2,"op":"scalar","value":3.7},{"id":3,"op":"scalar","value":2.1},{"id":4,"op":"scalar","value":2.0},{"id":5,"op":"fbm_noise","inputs":[2,3,4]},{"id":6,"op":"scalar","value":0.65},{"id":7,"op":"scalar","value":0.92},{"id":8,"op":"mix","inputs":[6,7,5]},{"id":9,"op":"scalar","value":0.0}],"outputs":{"tint":1,"roughness":8,"metallic":9}})"
			},
			{
				"neon_emissive", "Neon Cyan Emissive", "emissive",
				"High-output emissive cyan material for sci-fi accents and bloom.",
				R"({"version":1,"nodes":[{"id":1,"op":"color","value":[0.15,0.92,1.0]},{"id":2,"op":"scalar","value":0.18},{"id":3,"op":"scalar","value":2.5}],"outputs":{"tint":1,"roughness":2,"emissive":3}})"
			},
			{
				"thermal_stripes", "Thermal Kelvin Stripes", "procedural",
				"V9 warm 3200K to cool 8000K UV stripes pattern.",
				R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":3200},{"id":2,"op":"color_temperature","inputs":[1]},{"id":3,"op":"scalar","value":8000},{"id":4,"op":"color_temperature","inputs":[3]},{"id":5,"op":"uv_stripes","axis":"u","cells":4,"inputs":[2,4]},{"id":6,"op":"scalar","value":0.4}],"outputs":{"tint":5,"roughness":6}})"
			},
			{
				"wood_grain", "Procedural Wood Overlay", "natural",
				"V10 blend_overlay combining warm timber base and subtle contrast grain.",
				R"({"version":10,"nodes":[{"id":1,"op":"color","value":[0.54,0.34,0.18]},{"id":2,"op":"color","value":[0.62,0.44,0.26]},{"id":3,"op":"blend_overlay","inputs":[1,2]},{"id":4,"op":"scalar","value":0.68},{"id":5,"op":"scalar","value":0.0}],"outputs":{"tint":3,"roughness":4,"metallic":5}})"
			},
			{
				"frosted_ice", "Frosted Ice (10000K)", "natural",
				"Cool 10000K color temperature tint with smooth glossy frost finish.",
				R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":10000},{"id":2,"op":"color_temperature","inputs":[1]},{"id":3,"op":"scalar","value":0.16},{"id":4,"op":"scalar","value":0.05}],"outputs":{"tint":2,"roughness":3,"metallic":4}})"
			},
			{
				"studio_matte", "Studio Matte Clay", "utility",
				"Neutral mid-gray matte surface calibrated for lighting and exposure checks.",
				R"({"version":1,"nodes":[{"id":1,"op":"color","value":[0.5,0.5,0.5]},{"id":2,"op":"scalar","value":0.85},{"id":3,"op":"scalar","value":0.0}],"outputs":{"tint":1,"roughness":2,"metallic":3}})"
			}
		};
		return presets;
	}

	inline const MaterialPresetEntry* FindMaterialPreset(const QString& id)
	{
		for (const auto& preset : BuiltinMaterialPresets())
			if (id.compare(QString::fromLatin1(preset.id), Qt::CaseInsensitive) == 0)
				return &preset;
		return nullptr;
	}
}
