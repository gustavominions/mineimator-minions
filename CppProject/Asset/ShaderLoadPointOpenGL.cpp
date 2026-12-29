#include "Shader.hpp"

namespace CppProject
{
	BoolType Shader::LoadPointOpenGL(const QString& vsCode, const QString& fsCode)
	{
		if (!pointShader || !glPointMultiviewSupported)
			return false;
		
		QString gsCode = LoadGeometryCode("glsl");
		if (!gsCode.isEmpty())
		{
			QString pointVsCode = vsCode;
			QString pointFsCode = fsCode;
			pointVsCode.replace(0, pointVsCode.indexOf("\n"), "#version 430 core");
			pointFsCode.replace(0, pointFsCode.indexOf("\n"), "#version 430 core");
			const QStringList varyings = { "vPosition", "vTexCoord", "vColor", "_vObjIndex" };
			for (const QString& varying : varyings)
				pointVsCode.replace(QRegularExpression("\\b" + varying + "\\b"), "_point_" + (varying.startsWith("_") ? varying.mid(1) : varying));
			
			gsCode.prepend("#version 430\n");
			
			if (LoadProgramOpenGL(pointVsCode, pointFsCode, gsCode))
			{
				pointMultiviewUniform = uniformNameMap.value("_pointMultiview", -1);
				glPointEye = program->uniformLocation("_pointEye");
				glPointProjection = program->uniformLocation("_pointProjection");
				glPointVertical = program->uniformLocation("_pointVertical");

			#if !RELEASE_MODE
				SaveConvertedCode(pointVsCode, pointFsCode, "glsl", gsCode);
			#endif

				return true;
			}
		}

		WARNING("Using six-pass point shadows for " + name);

		return false;
	}
}
