#pragma once

#include <QByteArray>
#include <QString>

namespace CppProject::GradePresetFile
{
	inline constexpr int MaxBytes = 4096;

	inline bool NormalizeGradePresetUtf8(QByteArray& bytes)
	{
		if (bytes.isEmpty() || bytes.size() > MaxBytes)
			return false;
		QByteArray text = bytes;
		if (text.startsWith("\xef\xbb\xbf"))
			text.remove(0, 3);
		if (text.isEmpty() || QString::fromUtf8(text).toUtf8() != text)
			return false;
		bytes.swap(text);
		return true;
	}
}
