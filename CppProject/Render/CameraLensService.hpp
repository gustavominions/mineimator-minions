#pragma once

#include "Generated/Scripts.hpp"
#include "Render/CameraLensMath.hpp"
#include <QJsonObject>

class QDialog;

namespace CppProject::CameraLens
{
	struct Reading
	{
		double frame = 0;
		double sensorHeight = DefaultSensorHeight;
		double focal = 0;
		double verticalFov = 0;
		double horizontalFov = 0;
		double width = 0;
		double height = 0;
		bool keyframe = false;
	};

	bool Read(obj_timeline* camera, double sensorHeight, std::optional<double> frame,
		Reading& out, QString& error);
	bool Apply(obj_timeline* camera, double frame, double focal, double sensorHeight,
		Reading& out, bool& changed, QString& error);
	QJsonObject Json(const Reading& reading);
	QDialog* OpenEditor(obj_timeline* camera, double frame);
	void RequestEditor(obj_timeline* camera);
	void CloseEditor();
}
