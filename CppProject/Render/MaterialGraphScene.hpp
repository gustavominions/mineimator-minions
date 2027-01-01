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

	struct CompileCacheStats
	{
		qint64 hits = 0;
		qint64 misses = 0;
		int entries = 0;
	};

	CompileCacheStats CacheStats();
	void ClearCompileCache();
	std::shared_ptr<const Document> LoadDocument(const QString& text);
	std::shared_ptr<const Document> MakeDocument(Compiled compiled);
	std::shared_ptr<const Document> ReadGraphFile(const QString& path, QString& error);
	bool WriteGraphFile(const QString& path, const std::shared_ptr<const Document>& document, QString& writtenPath, QString& error);
	bool Supports(const obj_timeline* timeline);
	bool SetDocument(obj_timeline* timeline, std::shared_ptr<const Document> document);
	QJsonObject Describe(const obj_timeline* timeline);
	void Load(obj_timeline* timeline, const VarType& value);
	void Save(const obj_timeline* timeline);
	void Copy(Object* source, Object* target);
	void Apply(obj_timeline* timeline);
}
