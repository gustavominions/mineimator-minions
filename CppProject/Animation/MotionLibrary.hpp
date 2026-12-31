#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <vector>

namespace CppProject::Animation
{
	struct MotionKey
	{
		double frame;
		const char* part; // "" for root, or "left_leg", "right_leg", "left_arm", "right_arm", "body", "head"
		QJsonObject values;
	};

	struct MotionPreset
	{
		const char* id;
		const char* name;
		const char* description;
		double lengthFrames;
		double tempo;
		double defaultStridePerCycle; // world units moved forward along +Y per cycle (0 if in-place)
		std::vector<MotionKey> keys;
	};

	inline const std::vector<MotionPreset>& BuiltinMotionPresets()
	{
		static const std::vector<MotionPreset> presets{
			{
				"walk", "Walk Cycle (Reference)", "24fps 20-frame walk cycle from Walk.miframes with a closed return phase.",
				20.0, 24.0, 16.0,
				{
					// Exact reference keyframes from Walk.miframes
					{0,  "left_leg",  QJsonObject{{"POS_Y", 3}, {"POS_Z", 2}, {"ROT_X", 15}}},
					{0,  "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 0}}},
					{0,  "left_arm",  QJsonObject{{"ROT_X", -12}}},
					{0,  "right_arm", QJsonObject{{"ROT_X", 12}}},
					{5,  "left_leg",  QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", -15}}},
					{5,  "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 15}}},
					{5,  "left_arm",  QJsonObject{{"ROT_X", 12}}},
					{5,  "right_arm", QJsonObject{{"ROT_X", -12}}},
					{10, "left_leg",  QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 0}}},
					{10, "right_leg", QJsonObject{{"POS_Y", 3}, {"POS_Z", 2}, {"ROT_X", 15}}},
					{10, "left_arm",  QJsonObject{{"ROT_X", -12}}},
					{10, "right_arm", QJsonObject{{"ROT_X", 12}}},
					{15, "left_leg",  QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 15}}},
					{15, "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", -15}}},
					{15, "left_arm",  QJsonObject{{"ROT_X", -12}}},
					{15, "right_arm", QJsonObject{{"ROT_X", 12}}},
					{20, "left_leg",  QJsonObject{{"POS_Y", 3}, {"POS_Z", 2}, {"ROT_X", 15}}},
					{20, "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 0}}},
					{20, "left_arm",  QJsonObject{{"ROT_X", -12}}},
					{20, "right_arm", QJsonObject{{"ROT_X", 12}}}
				}
			},
			{
				"run", "Run Cycle (Reference)", "24fps 20-frame run cycle from Run.miframes with a closed return phase.",
				20.0, 24.0, 32.0,
				{
					// Exact reference keyframes from Run.miframes
					{0,  "left_leg",  QJsonObject{{"POS_Y", 4}, {"POS_Z", 0}, {"ROT_X", 75}}},
					{0,  "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 30}}},
					{0,  "body",      QJsonObject{{"ROT_X", 12}}},
					{0,  "left_arm",  QJsonObject{{"ROT_X", -55}}},
					{0,  "right_arm", QJsonObject{{"ROT_X", 45}}},
					{3,  "left_leg",  QJsonObject{{"POS_Y", 5}, {"POS_Z", 1}, {"ROT_X", 30}}},
					{3,  "right_leg", QJsonObject{{"POS_Y", -1}, {"POS_Z", -1}, {"ROT_X", 60}}},
					{6,  "left_leg",  QJsonObject{{"POS_Y", 2}, {"POS_Z", 1}, {"ROT_X", -45}}},
					{6,  "right_leg", QJsonObject{{"POS_Y", -1}, {"POS_Z", -1}, {"ROT_X", 90}}},
					{6,  "left_arm",  QJsonObject{{"ROT_X", 45}}},
					{6,  "right_arm", QJsonObject{{"ROT_X", -55}}},
					{10, "left_leg",  QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 30}}},
					{10, "right_leg", QJsonObject{{"POS_Y", 4}, {"POS_Z", 0}, {"ROT_X", 75}}},
					{13, "left_leg",  QJsonObject{{"POS_Y", -1}, {"POS_Z", -1}, {"ROT_X", 60}}},
					{13, "right_leg", QJsonObject{{"POS_Y", 5}, {"POS_Z", 1}, {"ROT_X", 30}}},
					{16, "left_leg",  QJsonObject{{"POS_Y", -1}, {"POS_Z", -1}, {"ROT_X", 90}}},
					{16, "right_leg", QJsonObject{{"POS_Y", 2}, {"POS_Z", 1}, {"ROT_X", -45}}},
					{16, "left_arm",  QJsonObject{{"ROT_X", -55}}},
					{16, "right_arm", QJsonObject{{"ROT_X", 45}}},
					{20, "left_leg",  QJsonObject{{"POS_Y", 4}, {"POS_Z", 0}, {"ROT_X", 75}}},
					{20, "right_leg", QJsonObject{{"POS_Y", 0}, {"POS_Z", 0}, {"ROT_X", 30}}},
					{20, "body",      QJsonObject{{"ROT_X", 12}}},
					{20, "left_arm",  QJsonObject{{"ROT_X", -55}}},
					{20, "right_arm", QJsonObject{{"ROT_X", 45}}}
				}
			},
			{
				"idle", "Idle Breathing", "24fps 48-frame subtle breathing idle cycle.",
				48.0, 24.0, 0.0,
				{
					{0,  "body",      QJsonObject{{"ROT_X", 0}}},
					{0,  "head",      QJsonObject{{"ROT_X", 0}, {"ROT_Z", 0}}},
					{0,  "left_arm",  QJsonObject{{"ROT_X", 2}}},
					{0,  "right_arm", QJsonObject{{"ROT_X", -2}}},
					{24, "body",      QJsonObject{{"ROT_X", 2.5}}},
					{24, "head",      QJsonObject{{"ROT_X", -2}, {"ROT_Z", 4}}},
					{24, "left_arm",  QJsonObject{{"ROT_X", -3}}},
					{24, "right_arm", QJsonObject{{"ROT_X", 3}}},
					{48, "body",      QJsonObject{{"ROT_X", 0}}},
					{48, "head",      QJsonObject{{"ROT_X", 0}, {"ROT_Z", 0}}},
					{48, "left_arm",  QJsonObject{{"ROT_X", 2}}},
					{48, "right_arm", QJsonObject{{"ROT_X", -2}}}
				}
			},
			{
				"turn", "90-Degree Turn", "24fps 20-frame turn with anticipation and follow-through.",
				20.0, 24.0, 0.0,
				{
					{0,  "head",      QJsonObject{{"ROT_Z", 0}}},
					{0,  "body",      QJsonObject{{"ROT_Z", 0}}},
					{4,  "head",      QJsonObject{{"ROT_Z", -12}}},
					{4,  "body",      QJsonObject{{"ROT_Z", -6}}},
					{14, "head",      QJsonObject{{"ROT_Z", 96}}},
					{14, "body",      QJsonObject{{"ROT_Z", 90}}},
					{20, "head",      QJsonObject{{"ROT_Z", 90}}},
					{20, "body",      QJsonObject{{"ROT_Z", 90}}}
				}
			},
			{
				"reach", "Reach & Grab", "24fps 24-frame right-arm reach with anticipation and settle.",
				24.0, 24.0, 0.0,
				{
					{0,  "body",      QJsonObject{{"ROT_X", 0}}},
					{0,  "right_arm", QJsonObject{{"ROT_X", 0}}},
					{5,  "body",      QJsonObject{{"ROT_X", -6}}},
					{5,  "right_arm", QJsonObject{{"ROT_X", -18}}},
					{16, "body",      QJsonObject{{"ROT_X", 14}}},
					{16, "right_arm", QJsonObject{{"ROT_X", 85}}},
					{24, "body",      QJsonObject{{"ROT_X", 10}}},
					{24, "right_arm", QJsonObject{{"ROT_X", 72}}}
				}
			},
			{
				"jump", "Jump & Land", "24fps 24-frame anticipation crouch, jump apex, and landing recovery.",
				24.0, 24.0, 12.0,
				{
					{0,  "",          QJsonObject{{"POS_Z", 0}}},
					{0,  "body",      QJsonObject{{"ROT_X", 0}}},
					{5,  "",          QJsonObject{{"POS_Z", -2}}},
					{5,  "body",      QJsonObject{{"ROT_X", 18}}},
					{5,  "left_arm",  QJsonObject{{"ROT_X", -35}}},
					{5,  "right_arm", QJsonObject{{"ROT_X", -35}}},
					{12, "",          QJsonObject{{"POS_Z", 18}}},
					{12, "body",      QJsonObject{{"ROT_X", -8}}},
					{12, "left_arm",  QJsonObject{{"ROT_X", 65}}},
					{12, "right_arm", QJsonObject{{"ROT_X", 65}}},
					{20, "",          QJsonObject{{"POS_Z", -1.5}}},
					{20, "body",      QJsonObject{{"ROT_X", 14}}},
					{24, "",          QJsonObject{{"POS_Z", 0}}},
					{24, "body",      QJsonObject{{"ROT_X", 0}}},
					{24, "left_arm",  QJsonObject{{"ROT_X", 0}}},
					{24, "right_arm", QJsonObject{{"ROT_X", 0}}}
				}
			}
		};
		return presets;
	}

	inline const MotionPreset* FindMotionPreset(const QString& id)
	{
		for (const auto& p : BuiltinMotionPresets())
			if (id.compare(QString::fromLatin1(p.id), Qt::CaseInsensitive) == 0)
				return &p;
		return nullptr;
	}
}
