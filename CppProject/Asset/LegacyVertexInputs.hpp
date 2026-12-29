#pragma once

#include <QRegularExpression>
#include <QString>

namespace CppProject
{
	inline bool NormalizeLegacyVertexInputs(QString& code)
	{
		static const QRegularExpression waveDecl(
			"^[ \\t]*attribute[ \\t]+vec4[ \\t]+in_Wave[ \\t]*;[ \\t\\r]*$",
			QRegularExpression::MultilineOption);
		static const QRegularExpression colorDecl(
			"^[ \\t]*attribute[ \\t]+vec4[ \\t]+in_Colour[ \\t]*;[ \\t\\r]*$",
			QRegularExpression::MultilineOption);
		static const QRegularExpression custom("\\bin_Custom\\b");
		if (!code.contains(waveDecl) || !code.contains(colorDecl) || code.contains(custom))
			return false;

		code.replace(waveDecl, "attribute vec4 in_Custom;");
		code.remove(colorDecl);
		code.replace(QRegularExpression("\\bin_Wave\\b"), "getVertexCustom(in_Custom)");
		code.replace(QRegularExpression("\\bin_Colour\\b"), "getVertexColor(in_Custom)");
		return true;
	}
}
