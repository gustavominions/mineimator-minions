#include "Asset/LegacyVertexInputs.hpp"

#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QSet>
#include <cassert>

int main(int argc, char** argv)
{
	assert(argc == 2);
	QDir root(QString::fromLocal8Bit(argv[1]));
	assert(root.exists());
	const QSet<QString> legacy = {
		"shader_alpha_test.vsh",
		"shader_final_depth_normal.vsh",
		"shader_final_emission_strength_gm.vsh",
		"shader_final_fog.vsh",
		"shader_final_gbuffer.vsh",
		"shader_final_gbuffer_gm.vsh",
		"shader_final_glint.vsh",
		"shader_final_light_point_shadowless.vsh",
		"shader_final_light_point_torch.vsh",
		"shader_final_light_spot_torch.vsh",
		"shader_final_light_sun_torch.vsh",
		"shader_final_material.vsh",
		"shader_final_subsurface.vsh",
	};
	QSet<QString> checked;
	for (const QString& name : root.entryList({"*.vsh"}, QDir::Files))
	{
		QFile file(root.filePath(name));
		assert(file.open(QIODevice::ReadOnly | QIODevice::Text));
		QString code = QTextStream(&file).readAll();
		const QString original = code;
		const bool changed = CppProject::NormalizeLegacyVertexInputs(code);
		assert(changed == legacy.contains(name));
		if (!changed)
		{
			assert(code == original);
			continue;
		}
		checked.insert(name);
		assert(!code.contains("in_Wave") && !code.contains("in_Colour"));
		assert(code.count("attribute vec4 in_Custom;") == 1);
		assert(code.count("getVertexCustom(in_Custom)") == original.count("in_Wave") - 1);
		assert(code.count("getVertexColor(in_Custom)") == original.count("in_Colour") - 1);

		QString expected = original;
		expected.replace("attribute vec4 in_Wave;", "attribute vec4 in_Custom;");
		expected.remove("attribute vec4 in_Colour;");
		expected.replace("in_Wave", "getVertexCustom(in_Custom)");
		expected.replace("in_Colour", "getVertexColor(in_Custom)");
		assert(code == expected);
		assert(!CppProject::NormalizeLegacyVertexInputs(code));
	}
	assert(checked == legacy);
}
