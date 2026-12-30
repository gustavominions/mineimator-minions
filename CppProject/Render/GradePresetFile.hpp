#pragma once

#include "Generated/Scripts.hpp"

namespace CppProject::GradePresetFile
{
	bool Read(const QString& path, ArrType& values, QString& error);
	bool Write(const QString& path, const QJsonObject& preset, QString& writtenPath, QString& error);
	void QueueDialog(bool save);
	void CloseDialog();
}
