#pragma once

#include "Generated/Scripts.hpp"
#include "Render/MaterialGraphJson.hpp"

namespace CppProject::MaterialGraph
{
	struct Document
	{
		QString serialized;
		std::optional<Compiled> compiled;
		QString error;
	};

	std::shared_ptr<const Document> LoadDocument(const QString& text);
	std::shared_ptr<const Document> MakeDocument(Compiled compiled);
	bool Supports(const obj_timeline* timeline);
	bool SetDocument(obj_timeline* timeline, std::shared_ptr<const Document> document);
	QJsonObject Describe(const obj_timeline* timeline);
	void Load(obj_timeline* timeline, const VarType& value);
	void Save(const obj_timeline* timeline);
	void Copy(Object* source, Object* target);
	void Apply(obj_timeline* timeline);
}
