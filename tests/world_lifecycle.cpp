#include "World/World.hpp"
#include "Asset/Object.hpp"
#include <QElapsedTimer>
#include <QFileInfo>

namespace CppProject
{
	void RunWorldLifecycleTest()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_WORLD_LIFECYCLE_FIXTURE");
		if (root.isEmpty() || !global::_app || !Region::loader || load_active())
			return;

		static QElapsedTimer deadline;
		static int phase = 0;
		static IntType resourceCount = 0;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
			throw QString("World lifecycle test timeout in phase ") + QString::number(phase);

		const QString output = QDir(root).filePath("selection.schem");
		ScopeAny scope(global::_app->id);
		auto begin = [&](const char* dimension)
		{
			world_import_begin(scope, true, null_);
			world_import_select_world(scope, StringType(root), StringType(dimension), false);
		};
		auto ready = [&](const QString& suffix)
		{
			return Region::loader->IsActive() &&
				!Region::loader->HasPause() &&
				World::currentRegionsDir.absolutePath() == QDir(root).filePath(suffix) &&
				World::regions.size() == 1 &&
				World::preview->mode == Preview::DEFAULT;
		};
		auto select = [&]
		{
			World::preview->selection = WorldBox(WorldVec(0, 64, 0), WorldVec(16, 80, 16));
		};
		auto closed = [&]
		{
			return !Region::loader->IsActive() && !Region::loader->HasPause() &&
				World::regions.isEmpty() && global::_app->window_state == "";
		};

		switch (phase)
		{
			case 0:
			{
				if (global::_app->window_state != "")
					return;
				popup_close(scope);
				project_reset(scope);
				const QString folder = QDir(root).filePath("project");
				QDir().mkpath(folder);
				global::_app->project_name = StringType("world-lifecycle");
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(QDir(folder).filePath("world-lifecycle.miproject"));
				begin("overworld");
				phase++;
				break;
			}

			case 1:
				if (ready("region"))
				{
					select();
					World::preview->exportFilename = output;
					World::preview->exportBox = World::preview->selection;
					Region::loader->Pause(RegionLoader::PauseAction::Export);
					phase++;
				}
				break;

			case 2:
				if (ready("region") && World::preview->exportFilename.isEmpty())
				{
					if (!QFileInfo(output).isFile() || QFileInfo(output).size() == 0)
						throw QString("World lifecycle test: selection not exported");
					world_import_select_world(scope, StringType(root), StringType("the_nether"), false);
					world_import_select_world(scope, StringType(root), StringType("overworld"), false);
					world_import_cancel();
					phase++;
				}
				break;

			case 3:
				if (closed())
				{
					begin("the_nether");
					phase++;
				}
				break;

			case 4:
				if (ready("DIM-1/region"))
				{
					select();
					resourceCount = Object::GetAll(ID_obj_resource).size();
					world_import_confirm();
					phase++;
				}
				break;

			case 5:
				if (closed())
				{
					if (Object::GetAll(ID_obj_resource).size() <= resourceCount)
						throw QString("World lifecycle test: import resource not created");
					begin("overworld");
					phase++;
				}
				break;

			case 6:
				if (Region::loader->IsActive() && World::currentRegionsDir.absolutePath() == QDir(root).filePath("region"))
				{
					DEBUG("world lifecycle checks passed");
					phase++;
					qApp->exit(0);
				}
				break;
		}
	}
}
