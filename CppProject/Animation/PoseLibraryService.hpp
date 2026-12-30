#pragma once

#include "Generated/Scripts.hpp"
#include <QJsonObject>

namespace CppProject
{
	struct PoseActionResult
	{
		QJsonObject value;
		QString error;
	};
	PoseActionResult CaptureNativePose(obj_timeline* root);
	PoseActionResult ApplyNativePose(obj_timeline* root, const QJsonObject& pose, RealType frame, bool grouped = false);
	PoseActionResult MirrorNativePose(obj_timeline* root, const QJsonObject& pose);
	PoseActionResult ExecutePoseLibraryAction(const QJsonObject& args);
	bool PoseLibraryEditorIdle();
	QString PoseLibraryTargetLabel(const QString& id);
	QString SelectedPoseLibraryTarget();
}
