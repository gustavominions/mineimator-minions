#pragma once

#include "Generated/Scripts.hpp"

class QDialog;

namespace CppProject::MaterialGraph
{
	QDialog* OpenEditor(obj_timeline* timeline);
	void RequestEditor(obj_timeline* timeline);
	void CloseEditor();
}
