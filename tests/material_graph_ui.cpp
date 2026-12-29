#include "Render/MaterialGraphEditor.hpp"
#include "Render/MaterialGraphScene.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <cstdio>
#include <exception>

namespace CppProject
{
	bool RunNativeShaderGraphUiTest()
	{
		if (qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SHADER_GRAPH_UI_TEST") != 1)
			return false;
		static bool started = false;
		if (started || !global::_app || load_active() || global::_app->window_state != "")
			return true;
		started = true;
		auto check = [](bool condition, const QString& reason) {
			if (!condition)
				throw reason;
		};

		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			QSet<IntType> previous;
			if (auto* list = FindList(global::_app->project_timeline_list))
				for (const auto& item : list->vec)
					previous.insert(item.value.ToInt());
			global::_app->bench_tab = e_bench_tab_SHAPE;
			idVar(global::_app->bench_settings, shape_type) = e_shape_type_CUBE;
			action_bench_create(scope, e_bench_button_CREATE, false);
			obj_timeline* timeline = nullptr;
			int created = 0;
			if (auto* list = FindList(global::_app->project_timeline_list))
				for (const auto& item : list->vec)
				{
					const IntType id = item.value.ToInt();
					if (previous.contains(id))
						continue;
					auto* candidate = ObjTypeOpt(obj_timeline, id);
					if (candidate && candidate->type == e_tl_type_CUBE)
					{
						timeline = candidate;
						++created;
					}
				}
			check(created == 1 && MaterialGraph::Supports(timeline), QString("native cube creation produced %1 new cubes").arg(created));
			tl_deselect_all();
			tl_select(ScopeAny(timeline->id));
			app_update_tl_edit(scope);
			const RealType historyBefore = global::_app->history_amount;
			QPointer<QDialog> dialog = MaterialGraph::OpenEditor(timeline);
			check(dialog && dialog->isVisible(), "native shader node dialog did not open");
			qApp->processEvents();

			auto* view = dialog->findChild<QGraphicsView*>("shaderCanvas");
			auto* type = dialog->findChild<QComboBox*>("shaderNodeType");
			auto* status = dialog->findChild<QLabel*>("shaderGraphStatus");
			check(view && type && status, "native shader graph controls missing");
			auto button = [&](const char* name) {
				auto* result = dialog->findChild<QPushButton*>(name);
				check(result != nullptr, QString("missing control %1").arg(name));
				result->click();
				qApp->processEvents();
			};
			auto add = [&](MaterialGraph::Op op) {
				const int index = type->findData(int(op));
				check(index >= 0, "operation missing from node palette");
				type->setCurrentIndex(index);
				button("shaderAddNode");
			};
			auto item = [&](MaterialGraph::NodeId id, const QString& role, int index = 0) {
				for (auto* candidate : view->scene()->items())
					if (candidate->data(0).toUInt() == id && candidate->data(1).toString() == role &&
						(role == "node" || candidate->data(2).toInt() == index))
						return candidate;
				throw QString("missing graphics item %1/%2/%3").arg(id).arg(role).arg(index);
			};
			auto pin = [&](MaterialGraph::NodeId id, const QString& role, int index = 0) {
				auto* target = item(id, role, index);
				view->ensureVisible(target, 20, 20);
				qApp->processEvents();
				const QPoint point = view->mapFromScene(target->scenePos());
				check(view->itemAt(point) == target, QString("pin is not visible %1/%2/%3").arg(id).arg(role).arg(index));
				auto* viewport = view->viewport();
				const QPoint globalPoint = viewport->mapToGlobal(point);
				const QPoint windowPoint = viewport->mapTo(dialog, point);
				QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(windowPoint), QPointF(globalPoint),
					Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), QPointF(windowPoint), QPointF(globalPoint),
					Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				const QString before = status->text();
				qApp->sendEvent(viewport, &press);
				const QString afterPress = status->text();
				qApp->sendEvent(viewport, &release);
				const QString afterRelease = status->text();
				qApp->processEvents();
				std::fprintf(stderr, "shader pin %u/%s/%d before='%s' press='%s' release='%s' final='%s' grab=%p\n",
					unsigned(id), qPrintable(role), index, qPrintable(before), qPrintable(afterPress), qPrintable(afterRelease),
					qPrintable(status->text()), static_cast<void*>(view->scene()->mouseGrabberItem()));
				std::fflush(stderr);
				if (role == "output")
					check(status->text() == QString("Connect output of node %1 to an input.").arg(id),
						QString("output pin %1 not selected: %2").arg(id).arg(status->text()));
			};
			auto setValue = [&](int field, const QString& value) {
				auto* input = dialog->findChild<QLineEdit*>(QString("shaderValue%1").arg(field));
				check(input && input->isVisible(), "constant inspector is not visible");
				input->setText(value);
				check(QMetaObject::invokeMethod(input, "editingFinished", Qt::DirectConnection), "constant editor signal unavailable");
			};

			add(MaterialGraph::Op::Scalar);
			add(MaterialGraph::Op::Color);
			setValue(0, "1");
			setValue(1, "0.25");
			setValue(2, "0");
			pin(2, "output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));

			pin(1, "output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(status->text().contains("types do not match"), QString("typed socket mismatch not rejected by canvas: %1").arg(status->text()));
			pin(0, "input", int(MaterialGraph::Socket::Roughness));

			add(MaterialGraph::Op::Clamp01);
			pin(3, "output");
			pin(3, "input");
			check(status->text().contains("cycle"), QString("cycle not rejected by canvas: %1").arg(status->text()));
			pin(1, "output");
			pin(3, "input");
			pin(3, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));

			check(!timeline->materialGraph && global::_app->history_amount == historyBefore,
				"unapplied UI draft modified native scene or history");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				global::_app->history_amount == historyBefore + 1, "Apply did not create exactly one native history action");
			auto outputs = timeline->materialGraph->compiled->outputs;
			check(outputs[std::size_t(MaterialGraph::Socket::Tint)] &&
				outputs[std::size_t(MaterialGraph::Socket::Tint)]->data == std::array<double, 3>{1, .25, 0} &&
				outputs[std::size_t(MaterialGraph::Socket::Roughness)] &&
				outputs[std::size_t(MaterialGraph::Socket::Roughness)]->data[0] == .5,
				"actual authored graph produced unexpected material values");
			button("shaderApplyGraph");
			check(global::_app->history_amount == historyBefore + 1, "redundant Apply added history");

			view->scene()->clearSelection();
			item(1, "node")->setSelected(true);
			setValue(0, "0.8");
			auto external = timeline->materialGraph->compiled->graph;
			for (auto& node : external.nodes)
				if (node.id == 1)
					node.constant[0] = .6;
			auto compiledExternal = MaterialGraph::Compile(external);
			check(bool(compiledExternal), "external graph compile failed");
			check(MaterialGraph::SetDocument(timeline, MaterialGraph::MakeDocument(std::move(compiledExternal))) && timeline->materialGraph,
				"external graph edit failed");
			const auto externalText = timeline->materialGraph->serialized;
			button("shaderApplyGraph");
			check(status->text().contains("changed elsewhere") && timeline->materialGraph->serialized == externalText,
				"stale UI draft overwrote external material edit");
			button("shaderReloadGraph");
			check(timeline->materialGraph->serialized == externalText, "Reload changed scene");

			add(MaterialGraph::Op::Scalar);
			project_reset(scope);
			qApp->processEvents();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			check(!dialog || !dialog->isVisible(), "project reset did not close pinned shader editor");
			std::fprintf(stderr, "native shader graph UI checks passed\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			MaterialGraph::CloseEditor();
			std::fprintf(stderr, "native shader graph UI failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			MaterialGraph::CloseEditor();
			std::fprintf(stderr, "native shader graph UI failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}
}
