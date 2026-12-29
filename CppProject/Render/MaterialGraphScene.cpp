#include "Render/MaterialGraphScene.hpp"

#include <QJsonDocument>
#include <QScopedValueRollback>

namespace CppProject::MaterialGraph
{
	constexpr int MaxDocumentBytes = 65536;

	std::shared_ptr<const Document> MakeDocument(Compiled compiled)
	{
		if (!compiled)
			return nullptr;
		auto document = std::make_shared<Document>();
		document->serialized = QString::fromUtf8(QJsonDocument(GraphJson(compiled)).toJson(QJsonDocument::Compact));
		document->compiled = std::move(compiled);
		return document;
	}

	std::shared_ptr<const Document> LoadDocument(const QString& text)
	{
		if (text.isEmpty())
			return nullptr;
		auto document = std::make_shared<Document>();
		document->serialized = text;
		const QByteArray bytes = text.toUtf8();
		if (bytes.size() > MaxDocumentBytes)
		{
			document->error = "graph document too large";
			return document;
		}
		QJsonParseError error{};
		const QJsonDocument json = QJsonDocument::fromJson(bytes, &error);
		if (error.error != QJsonParseError::NoError || !json.isObject())
		{
			document->error = "invalid graph document";
			return document;
		}
		Compiled compiled;
		if (!ReadGraph(json.object(), compiled, document->error))
			return document;
		return MakeDocument(std::move(compiled));
	}

	bool Supports(const obj_timeline* timeline)
	{
		return timeline && type_is_shape(timeline->type);
	}

	static QString Text(const std::shared_ptr<const Document>& document)
	{
		return document ? document->serialized : QString();
	}

	static void Install(obj_timeline* timeline, std::shared_ptr<const Document> document)
	{
		timeline->materialGraph = std::move(document);
		timeline->update_matrix = true;
		tl_update_matrix(ScopeAny(timeline->id));
		render_world_changed();
		global::_app->project_changed = true;
	}

	bool SetDocument(obj_timeline* timeline, std::shared_ptr<const Document> document)
	{
		if (!Supports(timeline) || (document && !document->compiled))
			return false;
		const QString before = Text(timeline->materialGraph);
		const QString after = Text(document);
		if (before == after)
			return true;
		QScopedValueRollback<VarType> target(global::tl_edit, VarType(timeline->id));
		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		history_set_var(ScopeAny(global::_app->id), ID_action_tl_material_graph,
			StringType(before), StringType(after), false);
		Install(timeline, std::move(document));
		return true;
	}

	QJsonObject Describe(const obj_timeline* timeline)
	{
		QJsonObject out{{"supported", Supports(timeline)}, {"graph", QJsonValue(QJsonValue::Null)},
			{"outputs", QJsonObject()}, {"status", "empty"}};
		const auto& document = timeline->materialGraph;
		if (document)
		{
			if (document->compiled)
			{
				out["graph"] = GraphJson(*document->compiled);
				out["outputs"] = OutputJson(*document->compiled);
				out["status"] = Supports(timeline) ? "active" : "unsupported_target";
			}
			else
			{
				out["status"] = "unavailable";
				out["error"] = document->error;
			}
		}
		return out;
	}

	void Load(obj_timeline* timeline, const VarType& value)
	{
		if (value.IsString())
			timeline->materialGraph = LoadDocument(value.ToStr().QStr());
	}

	void Save(const obj_timeline* timeline)
	{
		if (timeline->materialGraph)
			json_save_var("material_graph", json_string_encode(StringType(timeline->materialGraph->serialized)));
	}

	static std::shared_ptr<const Document>* Slot(Object* object)
	{
		if (object->subAssetId == ID_obj_timeline)
			return &static_cast<obj_timeline*>(object)->materialGraph;
		if (object->subAssetId == ID_obj_history_save)
			return &static_cast<obj_history_save*>(object)->materialGraph;
		return nullptr;
	}

	void Copy(Object* source, Object* target)
	{
		auto* from = Slot(source);
		auto* to = Slot(target);
		if (to)
			*to = from ? *from : nullptr;
	}

	void Apply(obj_timeline* timeline)
	{
		const auto& document = timeline->materialGraph;
		if (!document || !document->compiled || !Supports(timeline))
			return;
		const auto& outputs = document->compiled->outputs;
		auto value = [&](Socket socket) -> const std::optional<Value>& {
			return outputs[static_cast<std::size_t>(socket)];
		};
		if (const auto& tint = value(Socket::Tint))
		{
			const auto& rgb = tint->data;
			timeline->value_inherit[e_value_RGB_MUL] = make_color_rgb(
				IntType(std::lround(rgb[0] * 255.0)), IntType(std::lround(rgb[1] * 255.0)),
				IntType(std::lround(rgb[2] * 255.0)));
		}
		if (const auto& roughness = value(Socket::Roughness))
			timeline->value_inherit[e_value_ROUGHNESS] = roughness->data[0];
		if (const auto& metallic = value(Socket::Metallic))
			timeline->value_inherit[e_value_METALLIC] = metallic->data[0];
		if (const auto& emissive = value(Socket::Emissive))
			timeline->value_inherit[e_value_EMISSIVE] = std::min(emissive->data[0], double(no_limit));
	}
}

namespace CppProject
{
	void action_tl_material_graph(ScopeAny self, VarType text)
	{
		if (!global::history_undo && !global::history_redo)
			return;
		auto* timeline = ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
		if (timeline)
			MaterialGraph::Install(timeline, MaterialGraph::LoadDocument(text.ToStr().QStr()));
	}
}
