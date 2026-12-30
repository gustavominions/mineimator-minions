#include "Render/MaterialGraphJson.hpp"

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
}
