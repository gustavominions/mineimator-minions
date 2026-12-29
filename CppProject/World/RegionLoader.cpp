#include "World.hpp"

namespace CppProject
{
	RegionLoader::RegionLoader()
	{
		timer = new QTimer(this);
		timer->setInterval(50);
		connect(timer, &QTimer::timeout, this, &RegionLoader::UpdateLoadRegions);

		worker = new QThread;
		StringType::AddQThread(worker);
		VecType::AddQThread(worker);
		moveToThread(worker);
		worker->start();
	}

	void RegionLoader::Pause(PauseAction action)
	{
		const quint64 token = state.Pause(action);
		QMetaObject::invokeMethod(this, [this, token]
		{
			if (!state.Current(token))
				return;
			timer->stop();
			emit Paused(token);
		}, Qt::QueuedConnection);
	}

	void RegionLoader::Resume()
	{
		const quint64 token = state.Resume();
		QMetaObject::invokeMethod(this, [this, token]
		{
			if (state.Current(token) && state.Active())
				timer->start();
		}, Qt::QueuedConnection);
	}

	RegionLoader::PauseAction RegionLoader::TakePause(quint64 token)
	{
		return state.Take(token);
	}

	void RegionLoader::Stop()
	{
		if (!worker)
			return;
		state.Stop();
		QThread* owner = QThread::currentThread();
		QMetaObject::invokeMethod(this, [this, owner]
		{
			timer->stop();
			VecType::CleanHeapData();
			moveToThread(owner);
		}, Qt::BlockingQueuedConnection);
		worker->quit();
		worker->wait();

		deleteAndReset(worker);
	}

	void RegionLoader::UpdateLoadRegions()
	{
		if (!state.Active())
			return;

		for (Region* region : World::regions)
		{
			if (!state.Active())
				break;
			if (region->loadStatus == Region::LOADING)
				region->Load();
			if (region->unload)
				region->Unload();
		}

		if (state.Active())
		{
			for (Region* region : World::regions)
			{
				if (!state.Active())
					break;
				if (region->meshStatus == Region::UPDATE_MESH)
					region->UpdateMesh();
			}
		}

		VecType::CleanHeapData();
	}
}
