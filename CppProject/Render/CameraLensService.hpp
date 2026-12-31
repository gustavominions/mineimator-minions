#pragma once

#include "Generated/Scripts.hpp"
#include "Render/CameraLensMath.hpp"
#include <QJsonObject>
#include <QVector>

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

	struct FocusReading
	{
		double frame = 0;
		double opticalDepth = 0;
		double depth = 0;
		double previousDepth = 0;
	};

	struct LensTarget
	{
		obj_timeline* camera;
		double frame, focal, sensorHeight;
	};
	bool ApplyLenses(const QVector<LensTarget>& targets, QJsonObject& out, QString& error);

	struct ExposureTarget
	{
		obj_timeline* camera;
		double frame, stops;
	};
	bool ConfigureDof(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error);
	bool ConfigureBloom(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error);
	bool ConfigureGrade(obj_timeline* camera, double frame, const QJsonObject& edits, QJsonObject& out, QString& error);
	bool ReadExposure(obj_timeline* camera, double frame, QJsonObject& out, QString& error);
	bool ApplyExposures(const QVector<ExposureTarget>& targets, QJsonObject& out, QString& error);

	bool ReadCutSheet(int offset, int limit, QJsonObject& out, QString& error);
	bool ReadCut(double frame, QJsonObject& out, QString& error);
	bool ApplyCut(obj_timeline* camera, double frame, QJsonObject& out, QString& error);

	bool ReadFocus(obj_timeline* camera, obj_timeline* target, FocusReading& out, QString& error);
	bool ApplyFocus(obj_timeline* camera, obj_timeline* target, FocusReading& out, bool& changed, QString& error);
	QJsonObject Json(const FocusReading& reading);

	bool Read(obj_timeline* camera, double sensorHeight, std::optional<double> frame,
		Reading& out, QString& error);
	bool Apply(obj_timeline* camera, double frame, double focal, double sensorHeight,
		Reading& out, bool& changed, QString& error);
	QJsonObject Json(const Reading& reading);
	QDialog* OpenEditor(obj_timeline* camera, double frame);
	void RequestEditor(obj_timeline* camera);
	void CloseEditor();
}
