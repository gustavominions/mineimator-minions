#include "Render/GradePresetUtf8.hpp"
#include <QJsonDocument>
#include <cassert>
#include <cstdio>

using namespace CppProject::GradePresetFile;

int main()
{
	const QByteArray json("{\"version\":1}");
	const QByteArray bom("\xef\xbb\xbf", 3);
	QByteArray bytes = json;
	assert(NormalizeGradePresetUtf8(bytes) && bytes == json);
	bytes = bom + json;
	assert(NormalizeGradePresetUtf8(bytes) && bytes == json);
	assert(QJsonDocument::fromJson(bytes).isObject());
	const QByteArray formatted = " \r\n" + json + "\r\n";
	bytes = bom + formatted;
	assert(NormalizeGradePresetUtf8(bytes) && bytes == formatted);
	for (const auto invalid : {QByteArray(), bom, bom + bom + json, QByteArray("\xc3\x28", 2),
		bom + QByteArray("\xff", 1), QByteArray(MaxBytes + 1, ' '), bom + QByteArray(MaxBytes - 2, ' ')})
	{
		bytes = invalid;
		assert(!NormalizeGradePresetUtf8(bytes) && bytes == invalid);
	}
	bytes = bom + QByteArray(MaxBytes - 3, ' ');
	assert(NormalizeGradePresetUtf8(bytes) && bytes.size() == MaxBytes - 3);
	std::puts("native Qt grade UTF8 accepts one BOM and preserves strict byte bounds");
}
