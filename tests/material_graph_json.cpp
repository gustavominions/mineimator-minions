#include "Render/MaterialGraphJson.hpp"
#include "Render/MaterialPresetLibrary.hpp"

#include <QJsonDocument>
#include <cassert>

using namespace CppProject::MaterialGraph;

static QJsonObject Parse(const QByteArray& json)
{
	QJsonParseError error{};
	const QJsonDocument document = QJsonDocument::fromJson(json, &error);
	assert(error.error == QJsonParseError::NoError && document.isObject());
	return document.object();
}

static QByteArray Canonical(const Compiled& compiled)
{
	return QJsonDocument(GraphJson(compiled)).toJson(QJsonDocument::Compact);
}

int main()
{
	Compiled compiled;
	QString error;
	assert(ReadGraph(Parse(R"({"version":1,"nodes":[
		{"id":3,"op":"mix","inputs":[1,2,5]},
		{"id":1,"op":"color","value":[1,0,0]},
		{"id":5,"op":"scalar","value":0.25},
		{"id":2,"op":"color","value":[0,0,1]}],
		"outputs":{"tint":3,"roughness":5}})"), compiled, error));
	assert(error.isEmpty());
	const auto canonical = Canonical(compiled);
	const QJsonObject outputs = OutputJson(compiled);
	assert(outputs["tint"].toArray() == QJsonArray({0.75, 0.0, 0.25}));
	assert(outputs["roughness"].toDouble() == 0.25);
	assert(!outputs.contains("metallic"));

	Compiled roundtrip;
	assert(ReadGraph(Parse(canonical), roundtrip, error));
	assert(Canonical(roundtrip) == canonical);

	QJsonObject reordered = GraphJson(compiled);
	QJsonArray reversed;
	const auto nodes = reordered["nodes"].toArray();
	for (int i = nodes.size() - 1; i >= 0; --i)
		reversed.append(nodes[i]);
	reordered["nodes"] = reversed;
	assert(ReadGraph(reordered, roundtrip, error));
	assert(Canonical(roundtrip) == canonical);

	auto bad = [&](const char* json) {
		assert(!ReadGraph(Parse(json), roundtrip, error));
		assert(!error.isEmpty());
		assert(Canonical(roundtrip) == canonical);
	};
	bad(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1,"source":"x"}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":0,"op":"scalar","value":1}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":0.5,"op":"scalar","value":1}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"color","value":[1,0]}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"color","value":[1,true,0]}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"unknown","value":1}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{"bad":1}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{"roughness":0}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{"tint":1}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"clamp01","inputs":[1]}],"outputs":{}})");
	bad(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{},"extra":1})");
	bad(R"({"version":2,"nodes":[],"outputs":{}})");
	assert(ReadGraph(Parse(R"({"version":1,"nodes":[],"outputs":{}})"), roundtrip, error));
	assert(OutputJson(roundtrip).isEmpty());

	assert(ReadGraph(Parse(R"({"version":2,"nodes":[
		{"id":4,"op":"mix","inputs":[1,2,3]},
		{"id":3,"op":"uv_checker","cells":3},
		{"id":1,"op":"color","value":[1,0,0]},
		{"id":2,"op":"color","value":[0,0,1]}],"outputs":{"tint":4}})"), compiled, error));
	assert(compiled.checker && compiled.checker->spatial && compiled.checker->cells == 3);
	const auto spatial = Canonical(compiled);
	assert(GraphJson(compiled)["version"].toInt() == 2);
	const auto tint = OutputJson(compiled)["tint"].toObject();
	assert(tint["type"].toString() == "uv_checker" && tint["cells"].toInt() == 3);
	assert(tint["low"].toArray() == QJsonArray({1.0, 0.0, 0.0}));
	assert(tint["high"].toArray() == QJsonArray({0.0, 0.0, 1.0}));
	assert(ReadGraph(Parse(spatial), roundtrip, error) && Canonical(roundtrip) == spatial);
	auto badSpatial = [&](const char* json) {
		assert(!ReadGraph(Parse(json), roundtrip, error));
		assert(!error.isEmpty() && Canonical(roundtrip) == spatial);
	};
	badSpatial(R"({"version":1,"nodes":[{"id":1,"op":"uv_checker","cells":3}],"outputs":{}})");
	badSpatial(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":0}],"outputs":{}})");
	badSpatial(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":65}],"outputs":{}})");
	badSpatial(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":2.5}],"outputs":{}})");
	badSpatial(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":2},{"id":2,"op":"uv_checker","cells":2}],"outputs":{}})");
	badSpatial(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":2}],"outputs":{"roughness":1}})");
	assert(ReadGraph(Parse(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":64},
		{"id":2,"op":"subtract","inputs":[1,1]}],"outputs":{"metallic":2}})"), roundtrip, error));
	assert(roundtrip.checker && !roundtrip.checker->spatial && OutputJson(roundtrip)["metallic"].toDouble() == 0);
	assert(GraphJson(roundtrip)["version"].toInt() == 2);

	assert(ReadGraph(Parse(R"({"version":3,"nodes":[
		{"id":1,"op":"scalar","value":0.5},{"id":2,"op":"scalar","value":2},
		{"id":3,"op":"divide","inputs":[1,2]},{"id":4,"op":"one_minus","inputs":[3]}],
		"outputs":{"roughness":4}})"), compiled, error));
	assert(GraphJson(compiled)["version"].toInt() == 3 && OutputJson(compiled)["roughness"].toDouble() == .75);
	const auto math = Canonical(compiled);
	assert(ReadGraph(Parse(math), roundtrip, error) && Canonical(roundtrip) == math);
	auto badMath = [&](const char* json) {
		assert(!ReadGraph(Parse(json), roundtrip, error));
		assert(!error.isEmpty() && Canonical(roundtrip) == math);
	};
	badMath(R"({"version":1,"nodes":[{"id":1,"op":"scalar","value":1},{"id":2,"op":"absolute","inputs":[1]}],"outputs":{}})");
	badMath(R"({"version":2,"nodes":[{"id":1,"op":"uv_checker","cells":2},{"id":2,"op":"one_minus","inputs":[1]}],"outputs":{}})");
	badMath(R"({"version":3,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badMath(R"({"version":3,"nodes":[{"id":1,"op":"scalar","value":0},{"id":2,"op":"divide","inputs":[1,1]}],"outputs":{}})");
	badMath(R"({"version":3,"nodes":[{"id":1,"op":"uv_checker","cells":4},{"id":2,"op":"divide","inputs":[1,1]}],"outputs":{}})");
	assert(ReadGraph(Parse(R"({"version":3,"nodes":[{"id":1,"op":"uv_checker","cells":3},
		{"id":2,"op":"one_minus","inputs":[1]},{"id":3,"op":"color","value":[1,0,0]},
		{"id":4,"op":"color","value":[0,0,1]},{"id":5,"op":"mix","inputs":[3,4,2]}],
		"outputs":{"tint":5}})"), roundtrip, error));
	assert(roundtrip.checker && roundtrip.checker->spatial && GraphJson(roundtrip)["version"].toInt() == 3);
	const auto flip = OutputJson(roundtrip)["tint"].toObject();
	assert(flip["low"].toArray() == QJsonArray({0.0, 0.0, 1.0}));
	assert(flip["high"].toArray() == QJsonArray({1.0, 0.0, 0.0}));
	const auto spatialMath = Canonical(roundtrip);
	assert(ReadGraph(Parse(spatialMath), compiled, error) && Canonical(compiled) == spatialMath);

	assert(ReadGraph(Parse(R"({"version":4,"nodes":[{"id":3,"op":"uv_gradient","axis":"v","steps":16,"inputs":[1,2]},
		{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"color","value":[0,0,1]}],"outputs":{"tint":3}})"),
		compiled, error));
	assert(compiled.gradient && compiled.gradient->spatial && GraphJson(compiled)["version"].toInt() == 4);
	const auto ramp = OutputJson(compiled)["tint"].toObject();
	assert(ramp["type"].toString() == "uv_gradient" && ramp["axis"].toString() == "v" && ramp["steps"].toInt() == 16);
	assert(ramp["low"].toArray() == QJsonArray({1.0, 0.0, 0.0}));
	assert(ramp["high"].toArray() == QJsonArray({0.0, 0.0, 1.0}));
	const auto gradientJson = Canonical(compiled);
	assert(ReadGraph(Parse(gradientJson), roundtrip, error) && Canonical(roundtrip) == gradientJson);
	auto badGradient = [&](const char* json) {
		assert(!ReadGraph(Parse(json), roundtrip, error));
		assert(!error.isEmpty() && Canonical(roundtrip) == gradientJson);
	};
	badGradient(R"({"version":3,"nodes":[{"id":1,"op":"uv_gradient","axis":"u","steps":2,"inputs":[2,3]}],"outputs":{"tint":1}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"uv_gradient","axis":"x","steps":2,"inputs":[2,3]}],"outputs":{"tint":1}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"uv_gradient","axis":"u","steps":257,"inputs":[2,3]}],"outputs":{"tint":1}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"uv_gradient","axis":"u","steps":1,"inputs":[2,3]}],"outputs":{"tint":1}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"uv_gradient","axis":"u","steps":2.5,"inputs":[2,3]}],"outputs":{"tint":1}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"uv_checker","cells":2},{"id":2,"op":"uv_gradient","axis":"u","steps":2,"inputs":[3,4]}],"outputs":{"tint":2}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badGradient(R"({"version":4,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"color","value":[0,0,1]},
		{"id":3,"op":"uv_gradient","axis":"u","steps":16,"inputs":[1,2]},
		{"id":4,"op":"one_minus","inputs":[3]}],"outputs":{"tint":4}})");
	assert(ReadGraph(Parse(R"({"version":4,"nodes":[{"id":1,"op":"color","value":[1,0,0]},
		{"id":2,"op":"uv_gradient","axis":"u","steps":256,"inputs":[1,1]}],"outputs":{"tint":2}})"),
		roundtrip, error));
	assert(roundtrip.gradient && !roundtrip.gradient->spatial && GraphJson(roundtrip)["version"].toInt() == 4);
	assert(OutputJson(roundtrip)["tint"].toArray() == QJsonArray({1.0, 0.0, 0.0}));

	assert(ReadGraph(Parse(R"({"version":5,"nodes":[{"id":6,"op":"combine_rgb","inputs":[3,2,4]},
		{"id":1,"op":"color","value":[0.25,0.5,0.75]},{"id":2,"op":"red","inputs":[1]},
		{"id":3,"op":"green","inputs":[1]},{"id":4,"op":"blue","inputs":[1]},
		{"id":5,"op":"rgb_luma","inputs":[1]}],"outputs":{"tint":6,"roughness":5}})"), compiled, error));
	assert(GraphJson(compiled)["version"].toInt() == 5);
	assert(OutputJson(compiled)["tint"].toArray() == QJsonArray({.5,.25,.75}));
	assert(std::abs(OutputJson(compiled)["roughness"].toDouble() - .4649) < 1e-12);
	const auto channelJson = Canonical(compiled);
	assert(ReadGraph(Parse(channelJson), roundtrip, error) && Canonical(roundtrip) == channelJson);
	auto badChannels = [&](const char* json) {
		assert(!ReadGraph(Parse(json), roundtrip, error));
		assert(!error.isEmpty() && Canonical(roundtrip) == channelJson);
	};
	badChannels(R"({"version":1,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"red","inputs":[1]}],"outputs":{"roughness":2}})");
	badChannels(R"({"version":5,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badChannels(R"({"version":5,"nodes":[{"id":1,"op":"scalar","value":1},{"id":2,"op":"blue","inputs":[1]}],"outputs":{"roughness":2}})");
	badChannels(R"({"version":5,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"combine_rgb","inputs":[1,1,1]}],"outputs":{"tint":2}})");
	badChannels(R"({"version":5,"nodes":[{"id":1,"op":"uv_checker","cells":2},{"id":2,"op":"combine_rgb","inputs":[1,1,1]},
		{"id":3,"op":"red","inputs":[2]}],"outputs":{"roughness":3}})");
	badChannels(R"({"version":5,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"uv_gradient","axis":"u","steps":2,"inputs":[1,1]},
		{"id":3,"op":"red","inputs":[2]}],"outputs":{"tint":2,"roughness":3}})");
	assert(ReadGraph(Parse(R"({"version":5,"nodes":[{"id":1,"op":"uv_checker","cells":3},{"id":2,"op":"one_minus","inputs":[1]},
		{"id":3,"op":"combine_rgb","inputs":[1,2,1]}],"outputs":{"tint":3}})"), compiled, error));
	assert(compiled.checker && compiled.checker->spatial && GraphJson(compiled)["version"].toInt()==5);
	assert(OutputJson(compiled)["tint"].toObject()["low"].toArray()==QJsonArray({0.0,1.0,0.0}));
	assert(OutputJson(compiled)["tint"].toObject()["high"].toArray()==QJsonArray({1.0,0.0,1.0}));
	const auto channelChecker=Canonical(compiled);
	assert(ReadGraph(Parse(channelChecker),roundtrip,error) && Canonical(roundtrip)==channelChecker);
	assert(ReadGraph(Parse(R"({"version":5,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"red","inputs":[1]},
		{"id":3,"op":"green","inputs":[1]},{"id":4,"op":"combine_rgb","inputs":[3,3,2]},
		{"id":5,"op":"uv_gradient","axis":"v","steps":8,"inputs":[1,4]}],"outputs":{"tint":5,"metallic":3}})"), compiled, error));
	assert(compiled.gradient && compiled.gradient->spatial && GraphJson(compiled)["version"].toInt()==5);
	assert(OutputJson(compiled)["tint"].toObject()["low"].toArray()==QJsonArray({1.0,0.0,0.0}));
	assert(OutputJson(compiled)["tint"].toObject()["high"].toArray()==QJsonArray({0.0,0.0,1.0}));
	const auto channelGradient=Canonical(compiled);
	assert(ReadGraph(Parse(channelGradient),roundtrip,error) && Canonical(roundtrip)==channelGradient);
	assert(ReadGraph(Parse(R"({"version":6,"nodes":[{"id":1,"op":"scalar","value":0.25},{"id":2,"op":"scalar","value":0},
		{"id":3,"op":"scalar","value":1},{"id":4,"op":"remap01","inputs":[1,2,3]},{"id":5,"op":"smoothstep","inputs":[1,3,2]},
		{"id":6,"op":"step","inputs":[1,1]}],"outputs":{"roughness":4,"metallic":5,"emissive":6}})"),compiled,error));
	assert(GraphJson(compiled)["version"].toInt()==6 && OutputJson(compiled)["roughness"].toDouble()==.25 &&
		OutputJson(compiled)["metallic"].toDouble()==.84375 && OutputJson(compiled)["emissive"].toDouble()==1);
	const auto rangeJson=Canonical(compiled);
	assert(ReadGraph(Parse(rangeJson),roundtrip,error) && Canonical(roundtrip)==rangeJson);
	auto badRange=[&](const char* source) {
		assert(!ReadGraph(Parse(source),roundtrip,error));
		assert(!error.isEmpty() && Canonical(roundtrip)==rangeJson);
	};
	badRange(R"({"version":6,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badRange(R"({"version":5,"nodes":[{"id":1,"op":"scalar","value":1},{"id":2,"op":"step","inputs":[1,1]}],"outputs":{"roughness":2}})");
	badRange(R"({"version":6,"nodes":[{"id":1,"op":"scalar","value":1},{"id":2,"op":"remap01","inputs":[1,1,1]}],"outputs":{"roughness":2}})");
	badRange(R"({"version":6,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"step","inputs":[1,1]}],"outputs":{"roughness":2}})");
	assert(ReadGraph(Parse(R"({"version":6,"nodes":[{"id":1,"op":"uv_checker","cells":3},{"id":2,"op":"scalar","value":0.5},
		{"id":3,"op":"step","inputs":[1,2]},{"id":4,"op":"one_minus","inputs":[3]},
		{"id":5,"op":"combine_rgb","inputs":[3,4,3]}],"outputs":{"tint":5}})"),compiled,error));
	assert(compiled.checker && compiled.checker->spatial && GraphJson(compiled)["version"].toInt()==6);
	assert(OutputJson(compiled)["tint"].toObject()["low"].toArray()==QJsonArray({0.0,1.0,0.0}));
	assert(OutputJson(compiled)["tint"].toObject()["high"].toArray()==QJsonArray({1.0,0.0,1.0}));
	assert(ReadGraph(Parse(R"({"version":7,"nodes":[{"id":1,"op":"color","value":[1,0,0]},
		{"id":2,"op":"scalar","value":0.25},{"id":3,"op":"hue_shift","inputs":[1,2]},
		{"id":4,"op":"scalar","value":0.5},{"id":5,"op":"hsv_saturation","inputs":[3,4]}],"outputs":{"tint":5}})"),compiled,error));
	assert(GraphJson(compiled)["version"].toInt()==7 &&
		OutputJson(compiled)["tint"].toArray()==QJsonArray({.75,1.0,.5}));
	const auto hsvJson=Canonical(compiled);
	assert(ReadGraph(Parse(hsvJson),roundtrip,error) && Canonical(roundtrip)==hsvJson);
	auto badHsv=[&](const char* source) {
		assert(!ReadGraph(Parse(source),roundtrip,error));
		assert(!error.isEmpty() && Canonical(roundtrip)==hsvJson);
	};
	badHsv(R"({"version":7,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badHsv(R"({"version":6,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"scalar","value":1},{"id":3,"op":"hue_shift","inputs":[1,2]}],"outputs":{"tint":3}})");
	badHsv(R"({"version":7,"nodes":[{"id":1,"op":"color","value":[1.1,0,0]},{"id":2,"op":"scalar","value":1},{"id":3,"op":"hue_shift","inputs":[1,2]}],"outputs":{"tint":3}})");
	badHsv(R"({"version":7,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"scalar","value":-1},{"id":3,"op":"hsv_saturation","inputs":[1,2]}],"outputs":{"tint":3}})");
	badHsv(R"({"version":7,"nodes":[{"id":1,"op":"scalar","value":1},{"id":2,"op":"hue_shift","inputs":[1,1]}],"outputs":{"tint":2}})");
	assert(ReadGraph(Parse(R"({"version":8,"nodes":[{"id":1,"op":"color","value":[1,0,0]},
		{"id":2,"op":"color","value":[0,1,1]},{"id":3,"op":"uv_stripes","axis":"v","cells":64,"inputs":[1,2]}],"outputs":{"tint":3}})"),compiled,error));
	assert(compiled.gradient && compiled.gradient->pattern==GradientPattern::Stripes &&
		GraphJson(compiled)["version"].toInt()==8 && OutputJson(compiled)["tint"].toObject()["cells"].toInt()==64);
	const auto stripeJson=Canonical(compiled);
	assert(ReadGraph(Parse(stripeJson),roundtrip,error) && Canonical(roundtrip)==stripeJson);
	auto badStripe=[&](const char* source) {
		assert(!ReadGraph(Parse(source),roundtrip,error));
		assert(!error.isEmpty() && Canonical(roundtrip)==stripeJson);
	};
	badStripe(R"({"version":8,"nodes":[{"id":1,"op":"scalar","value":1}],"outputs":{}})");
	badStripe(R"({"version":7,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"uv_stripes","axis":"u","cells":1,"inputs":[1,1]}],"outputs":{"tint":2}})");
	badStripe(R"({"version":8,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"uv_stripes","axis":"u","cells":0,"inputs":[1,1]}],"outputs":{"tint":2}})");
	badStripe(R"({"version":8,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"uv_stripes","axis":"u","cells":65,"inputs":[1,1]}],"outputs":{"tint":2}})");
	badStripe(R"({"version":8,"nodes":[{"id":1,"op":"color","value":[1,0,0]},{"id":2,"op":"uv_stripes","axis":"u","cells":1,"inputs":[1,1]},
		{"id":3,"op":"red","inputs":[2]}],"outputs":{"roughness":3,"tint":2}})");
	assert(ReadGraph(Parse(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":6500},
		{"id":2,"op":"color_temperature","inputs":[1]}],"outputs":{"tint":2}})"),compiled,error));
	assert(GraphJson(compiled)["version"].toInt()==9 && OutputJson(compiled)["tint"].toArray()==QJsonArray({1.0,1.0,1.0}));
	const auto temperatureJson=Canonical(compiled);
	assert(ReadGraph(Parse(temperatureJson),roundtrip,error) && Canonical(roundtrip)==temperatureJson);
	auto badTemperature=[&](const char* source) {
		assert(!ReadGraph(Parse(source),roundtrip,error));
		assert(!error.isEmpty() && Canonical(roundtrip)==temperatureJson);
	};
	badTemperature(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":6500}],"outputs":{}})");
	badTemperature(R"({"version":8,"nodes":[{"id":1,"op":"scalar","value":6500},{"id":2,"op":"color_temperature","inputs":[1]}],"outputs":{"tint":2}})");
	badTemperature(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":999},{"id":2,"op":"color_temperature","inputs":[1]}],"outputs":{"tint":2}})");
	badTemperature(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":20001},{"id":2,"op":"color_temperature","inputs":[1]}],"outputs":{"tint":2}})");
	badTemperature(R"({"version":9,"nodes":[{"id":1,"op":"color","value":[1,1,1]},{"id":2,"op":"color_temperature","inputs":[1]}],"outputs":{"tint":2}})");
	assert(ReadGraph(Parse(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":3200},{"id":2,"op":"color_temperature","inputs":[1]},
		{"id":3,"op":"scalar","value":8000},{"id":4,"op":"color_temperature","inputs":[3]},
		{"id":5,"op":"uv_stripes","axis":"u","cells":4,"inputs":[2,4]}],"outputs":{"tint":5}})"),compiled,error));
	assert(compiled.gradient && GraphJson(compiled)["version"].toInt()==9 &&
		(compiled.gradient->tint[0]==std::array<std::uint8_t,3>{255,141,50}) &&
		(compiled.gradient->tint[1]==std::array<std::uint8_t,3>{194,215,255}));
	const auto thermalStripe=Canonical(compiled);
	assert(ReadGraph(Parse(thermalStripe),roundtrip,error) && Canonical(roundtrip)==thermalStripe);

	// V10 procedural/blend JSON roundtrip + built-in material presets validation
	assert(ReadGraph(Parse(R"({"version":10,"nodes":[{"id":1,"op":"scalar","value":2.5},{"id":2,"op":"scalar","value":1.5},{"id":3,"op":"scalar","value":2.0},{"id":4,"op":"fbm_noise","inputs":[1,2,3]}],"outputs":{"roughness":4}})"),compiled,error));
	assert(GraphJson(compiled)["version"].toInt()==10);
	const auto v10Json=Canonical(compiled);
	assert(ReadGraph(Parse(v10Json),roundtrip,error) && Canonical(roundtrip)==v10Json);
	assert(!ReadGraph(Parse(R"({"version":10,"nodes":[{"id":1,"op":"scalar","value":0.5}],"outputs":{"roughness":1}})"),roundtrip,error));
	assert(!ReadGraph(Parse(R"({"version":9,"nodes":[{"id":1,"op":"scalar","value":2.5},{"id":2,"op":"scalar","value":1.5},{"id":3,"op":"scalar","value":2.0},{"id":4,"op":"fbm_noise","inputs":[1,2,3]}],"outputs":{"roughness":4}})"),roundtrip,error));
	for (const auto& preset : BuiltinMaterialPresets())
	{
		Compiled presetCompiled;
		QString presetErr;
		assert(ReadGraph(Parse(preset.graphJson), presetCompiled, presetErr));
		assert(presetCompiled);
	}
}
