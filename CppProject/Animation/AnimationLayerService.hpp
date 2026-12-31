#pragma once
#include <QJsonObject>
#include <QString>

namespace CppProject
{
	struct AnimationLayerActionResult
	{
		QJsonObject value;
		QString error;

		bool ok() const { return error.isEmpty(); }
	};

	bool AnimationLayerEditorIdle();
	AnimationLayerActionResult ExecuteAnimationLayerAction(const QString& name, const QJsonObject& args);
}
