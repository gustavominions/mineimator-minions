#include "Render/MaterialGraphEditor.hpp"
#include "Render/MaterialGraphScene.hpp"
#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QKeyEvent>
#include <QTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QWheelEvent>
#include <QSpinBox>
#include <QJsonDocument>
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
			auto pin = [&](MaterialGraph::NodeId id, const QString& role, int index = 0, Qt::MouseButton mouse = Qt::LeftButton) {
				auto* target = item(id, role, index);
				view->ensureVisible(target, 20, 20);
				qApp->processEvents();
				const QPoint point = view->mapFromScene(target->scenePos());
				check(view->itemAt(point) == target, QString("pin is not visible %1/%2/%3").arg(id).arg(role).arg(index));
				auto* viewport = view->viewport();
				const QPoint globalPoint = viewport->mapToGlobal(point);
				const QPoint windowPoint = viewport->mapTo(dialog, point);
				QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(windowPoint), QPointF(globalPoint),
					mouse, mouse, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), QPointF(windowPoint), QPointF(globalPoint),
					mouse, Qt::NoButton, Qt::NoModifier);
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
				if (role == "output" && mouse == Qt::LeftButton)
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

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "clear after reload failed");
			const RealType spatialHistory = global::_app->history_amount;

			add(MaterialGraph::Op::Color);
			setValue(0, "1"); setValue(1, "0"); setValue(2, "0");
			add(MaterialGraph::Op::Color);
			setValue(0, "0"); setValue(1, "0"); setValue(2, "1");
			const int checkerIndex = type->findText("uv_checker");
			check(checkerIndex >= 0, "UV checker missing from node palette");
			type->setCurrentIndex(checkerIndex);
			button("shaderAddNode");
			auto* cells = dialog->findChild<QSpinBox*>("shaderCheckerCells");
			check(cells && cells->isVisible() && cells->minimum() == 1 &&
				cells->maximum() == 64 && cells->value() == 3, "UV checker inspector missing or invalid");
			cells->setValue(100);
			check(cells->value() == 64, "UV checker upper bound");
			cells->setValue(0);
			check(cells->value() == 1, "UV checker lower bound");
			cells->setValue(3);
			button("shaderAddNode");
			check(status->text().contains("Only one UV checker"), "duplicate UV checker accepted");
			add(MaterialGraph::Op::Mix);
			pin(1, "output");
			pin(4, "input", 0);
			pin(2, "output");
			pin(4, "input", 1);
			pin(3, "output");
			pin(4, "input", 2);
			pin(4, "output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			pin(3, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			check(status->text().contains("spatial roughness is not supported"), "spatial scalar restriction not enforced");
			button("shaderApplyGraph");
			check(!timeline->materialGraph && global::_app->history_amount == spatialHistory,
				"invalid spatial draft changed scene or history");
			pin(0, "input", int(MaterialGraph::Socket::Roughness), Qt::RightButton);

			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				timeline->materialGraph->compiled->checker && timeline->materialGraph->compiled->checker->spatial &&
				global::_app->history_amount == spatialHistory + 1, "spatial Apply failed or wrong history count");
			const auto spatialText = timeline->materialGraph->serialized;
			const QJsonObject nativeGraph = MaterialGraph::GraphJson(*timeline->materialGraph->compiled);
			const auto parsed = QJsonDocument::fromJson(R"({"version":2,"nodes":[{"id":1,"op":"color","value":[1,0,0]},
				{"id":2,"op":"color","value":[0,0,1]},{"id":3,"op":"uv_checker","cells":3},
				{"id":4,"op":"mix","inputs":[1,2,3]}],"outputs":{"tint":4}})").object();
			MaterialGraph::Compiled parsedGraph;
			QString graphError;
			check(MaterialGraph::ReadGraph(parsed, parsedGraph, graphError) && nativeGraph == parsed &&
				MaterialGraph::MakeDocument(std::move(parsedGraph))->serialized == spatialText,
				"canvas V2 graph differs from external graph service");
			button("shaderApplyGraph");
			check(global::_app->history_amount == spatialHistory + 1, "spatial no-op Apply added history");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			check(cells->isVisible() && cells->value() == 3, "reload lost UV checker cells");
			cells->setValue(4);
			QJsonObject externalChecker = nativeGraph;
			QJsonArray externalNodes = externalChecker["nodes"].toArray();
			QJsonObject maskNode = externalNodes[2].toObject();
			maskNode["cells"] = 5;
			externalNodes[2] = maskNode;
			externalChecker["nodes"] = externalNodes;
			MaterialGraph::Compiled changedGraph;
			check(MaterialGraph::ReadGraph(externalChecker, changedGraph, graphError) &&
				MaterialGraph::SetDocument(timeline, MaterialGraph::MakeDocument(std::move(changedGraph))),
				"external spatial graph update failed");
			button("shaderApplyGraph");
			check(status->text().contains("changed elsewhere") && timeline->materialGraph->compiled->checker->cells == 5,
				"stale spatial draft overwrote external graph");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			check(cells->isVisible() && cells->value() == 5, "external V2 reload lost cells");
			button("shaderDeleteNode");
			check(!cells->isVisible(), "deleted UV checker inspector remained visible");
			button("shaderClearGraph");
			add(MaterialGraph::Op::Scalar);
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled && !timeline->materialGraph->compiled->checker &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 1, "V2 removal did not return to V1");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V3 setup clear failed");
			const RealType mathHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Scalar);
			setValue(0, "0.25");
			add(MaterialGraph::Op::OneMinus);
			pin(1, "output");
			pin(2, "input");
			pin(2, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			check(!timeline->materialGraph && global::_app->history_amount == mathHistory, "V3 draft mutated scene");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 3 &&
				timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Roughness)]->data[0] == 0.75 &&
				global::_app->history_amount == mathHistory + 1, "V3 canvas Apply failed");
			const auto mathText = timeline->materialGraph->serialized;
			MaterialGraph::Compiled mathParsed;
			check(MaterialGraph::ReadGraph(QJsonDocument::fromJson(mathText.toUtf8()).object(), mathParsed, graphError) &&
				MaterialGraph::MakeDocument(std::move(mathParsed))->serialized == mathText,
				"V3 canvas graph does not roundtrip through shared parser");
			button("shaderApplyGraph");
			check(global::_app->history_amount == mathHistory + 1, "V3 no-op Apply added history");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(1, "node")->setSelected(true);
			setValue(0, "0.5");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 3 &&
				timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Roughness)]->data[0] == 0.5 &&
				global::_app->history_amount == mathHistory + 2, "V3 reload/edit lost version or result");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V4 setup clear failed");
			const RealType gradientHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Color);
			setValue(0, "1"); setValue(1, "0"); setValue(2, "0");
			add(MaterialGraph::Op::Color);
			setValue(0, "0"); setValue(1, "0"); setValue(2, "1");
			add(MaterialGraph::Op::Gradient);
			auto* gradientAxis = dialog->findChild<QComboBox*>("shaderGradientAxis");
			auto* gradientSteps = dialog->findChild<QSpinBox*>("shaderGradientSteps");
			check(gradientAxis && gradientAxis->isVisible() && gradientSteps && gradientSteps->isVisible() &&
				gradientSteps->value() == 256 && gradientSteps->minimum() == 2 && gradientSteps->maximum() == 256,
				"UV gradient inspector missing or invalid");
			gradientAxis->setCurrentIndex(gradientAxis->findText("v"));
			gradientSteps->setValue(1);
			check(gradientSteps->value() == 2, "UV gradient lower bound");
			gradientSteps->setValue(257);
			check(gradientSteps->value() == 256, "UV gradient upper bound");
			gradientSteps->setValue(8);
			type->setCurrentIndex(type->findText("uv_checker"));
			button("shaderAddNode");
			check(status->text().contains("Only one spatial node"), "multiple spatial nodes accepted");
			pin(1, "output");
			pin(3, "input", 0);
			pin(2, "output");
			pin(3, "input", 1);
			pin(3, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			check(status->text().contains("directly to tint"), "gradient scalar connection accepted");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(!timeline->materialGraph && global::_app->history_amount == gradientHistory, "gradient draft mutated scene");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				timeline->materialGraph->compiled->gradient && timeline->materialGraph->compiled->gradient->spatial &&
				global::_app->history_amount == gradientHistory + 1, "gradient Apply or history failed");
			const auto rampText = timeline->materialGraph->serialized;
			const QJsonObject rampGraph = MaterialGraph::GraphJson(*timeline->materialGraph->compiled);
			check(rampGraph["version"].toInt() == 4 &&
				rampGraph["nodes"].toArray()[2].toObject()["axis"].toString() == "v" &&
				rampGraph["nodes"].toArray()[2].toObject()["steps"].toInt() == 8, "gradient graph version or fields lost");
			MaterialGraph::Compiled rampParsed;
			check(MaterialGraph::ReadGraph(rampGraph, rampParsed, graphError) &&
				MaterialGraph::MakeDocument(std::move(rampParsed))->serialized == rampText, "gradient canvas graph did not roundtrip");
			button("shaderApplyGraph");
			check(global::_app->history_amount == gradientHistory + 1, "gradient no-op Apply added history");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			check(gradientAxis->isVisible() && gradientAxis->currentText() == "v" &&
				gradientSteps->isVisible() && gradientSteps->value() == 8, "gradient reload lost metadata");
			gradientAxis->setCurrentIndex(gradientAxis->findText("u"));
			gradientSteps->setValue(16);
			button("shaderApplyGraph");
			check(timeline->materialGraph->compiled->gradient->axis == MaterialGraph::GradientAxis::U &&
				timeline->materialGraph->compiled->gradient->steps == 16 &&
				global::_app->history_amount == gradientHistory + 2, "gradient reload/edit failed");
			const auto singletonText = timeline->materialGraph->serialized;
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			button("shaderDuplicateNodes");
			check(status->text().contains("spatial node cannot be duplicated") &&
				timeline->materialGraph->serialized == singletonText &&
				global::_app->history_amount == gradientHistory + 2, "spatial singleton duplicate was not rejected");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V5 setup clear failed");
			const RealType channelHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Color);
			setValue(0, "0.25"); setValue(1, "0.5"); setValue(2, "0.75");
			add(MaterialGraph::Op::Scalar);
			add(MaterialGraph::Op::Red);
			pin(2, "output");
			pin(3, "input");
			check(status->text().contains("types do not match"), "scalar input accepted by red extraction");
			pin(1, "output");
			pin(3, "input");
			add(MaterialGraph::Op::Green);
			pin(1, "output");
			pin(4, "input");
			add(MaterialGraph::Op::Blue);
			pin(1, "output");
			pin(5, "input");
			add(MaterialGraph::Op::CombineRgb);
			pin(1, "output");
			pin(6, "input", 0);
			check(status->text().contains("types do not match"), "RGB input accepted by combine scalar socket");
			pin(5, "output");
			pin(6, "input", 0);
			pin(3, "output");
			pin(6, "input", 1);
			pin(4, "output");
			pin(6, "input", 2);
			pin(6, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			check(status->text().contains("types do not match"), "combined RGB output accepted by scalar material output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			pin(3, "output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(status->text().contains("types do not match"), "extracted scalar output accepted by tint");
			pin(0, "input", int(MaterialGraph::Socket::Metallic));
			pin(4, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			add(MaterialGraph::Op::RgbLuma);
			pin(1, "output");
			pin(7, "input");
			pin(7, "output");
			pin(0, "input", int(MaterialGraph::Socket::Emissive));
			check(!timeline->materialGraph && global::_app->history_amount == channelHistory, "V5 draft mutated scene");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 5 &&
				global::_app->history_amount == channelHistory + 1, "V5 Apply failed or wrong history count");
			const auto channelOutputs = timeline->materialGraph->compiled->outputs;
			for (const auto& output : channelOutputs)
				check(bool(output), "V5 material output missing");
			check(channelOutputs[std::size_t(MaterialGraph::Socket::Tint)]->data == std::array<double,3>{.75,.25,.5} &&
				channelOutputs[std::size_t(MaterialGraph::Socket::Roughness)]->data[0] == .5 &&
				channelOutputs[std::size_t(MaterialGraph::Socket::Metallic)]->data[0] == .25 &&
				std::abs(channelOutputs[std::size_t(MaterialGraph::Socket::Emissive)]->data[0]-.4649) < 1e-12,
				"V5 authored channel outputs differ");
			const auto channelText = timeline->materialGraph->serialized;
			MaterialGraph::Compiled channelParsed;
			check(MaterialGraph::ReadGraph(QJsonDocument::fromJson(channelText.toUtf8()).object(), channelParsed, graphError) &&
				MaterialGraph::MakeDocument(std::move(channelParsed))->serialized == channelText, "V5 native canvas graph did not roundtrip");
			button("shaderApplyGraph");
			check(global::_app->history_amount == channelHistory + 1, "V5 no-op Apply added history");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(1, "node")->setSelected(true);
			setValue(0, "0.5");
			button("shaderApplyGraph");
			check(timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Tint)]->data ==
				std::array<double,3>{.75,.5,.5} &&
				timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Metallic)]->data[0] == .5 &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 5 &&
				global::_app->history_amount == channelHistory + 2, "V5 reload/edit lost type, result or history");
			std::fprintf(stderr, "native V5 shader channel pins and graph checks passed\n");
			add(MaterialGraph::Op::Remap01);
			pin(1, "output");
			pin(8, "input", 2);
			check(status->text().contains("types do not match"), "RGB entered scalar range bound");
			pin(4, "output");
			pin(8, "input", 0);
			pin(3, "output");
			pin(8, "input", 1);
			pin(5, "output");
			pin(8, "input", 2);
			pin(8, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			add(MaterialGraph::Op::Smoothstep);
			pin(5, "output");
			pin(9, "input", 0);
			pin(3, "output");
			pin(9, "input", 1);
			pin(5, "output");
			pin(9, "input", 2);
			pin(9, "output");
			pin(0, "input", int(MaterialGraph::Socket::Metallic));
			add(MaterialGraph::Op::Step);
			pin(3, "output");
			pin(10, "input", 0);
			pin(4, "output");
			pin(10, "input", 1);
			pin(10, "output");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(status->text().contains("types do not match"), "scalar range output entered tint");
			pin(0, "input", int(MaterialGraph::Socket::Emissive));
			check(global::_app->history_amount == channelHistory + 2, "V6 draft mutated history");
			button("shaderApplyGraph");
			const auto rangeOutputs = timeline->materialGraph->compiled->outputs;
			check(rangeOutputs[std::size_t(MaterialGraph::Socket::Roughness)]->data[0] == 0 &&
				rangeOutputs[std::size_t(MaterialGraph::Socket::Metallic)]->data[0] == 1 &&
				rangeOutputs[std::size_t(MaterialGraph::Socket::Emissive)]->data[0] == 1 &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 6 &&
				global::_app->history_amount == channelHistory + 3, "V6 native range graph Apply failed");
			button("shaderReloadGraph");
			button("shaderApplyGraph");
			check(global::_app->history_amount == channelHistory + 3, "V6 reload/no-op added history");
			std::fprintf(stderr, "native V6 shader range pins and graph checks passed\n");

			QTemporaryDir reuseFolder;
			check(reuseFolder.isValid(), "could not create native graph reuse fixture");
			const QString graphPath = reuseFolder.filePath("saved.migraph");
			auto chooseFile = [&](const char* control, const QString& path) {
				button(control);
				QPointer<QFileDialog> picker = dialog->findChild<QFileDialog*>("shaderGraphFileDialog");
				check(picker && picker->isVisible(), "graph file dialog did not open");
				const QFileInfo file(path);
				auto waitFor = [&](auto predicate) {
					QElapsedTimer timer;
					timer.start();
					while (!predicate() && timer.elapsed() < 5000)
					{
						QEventLoop events;
						QTimer::singleShot(10, &events, &QEventLoop::quit);
						events.exec();
					}
					return predicate();
				};
				picker->setDirectory(file.absolutePath());
				QPointer<QLineEdit> edit = picker->findChild<QLineEdit*>("fileNameEdit");
				QPointer<QDialogButtonBox> buttons = picker->findChild<QDialogButtonBox*>("buttonBox");
				check(edit && buttons, "native graph chooser filename or button box missing");
				QPointer<QPushButton> accept = buttons->button(picker->acceptMode() == QFileDialog::AcceptSave ?
					QDialogButtonBox::Save : QDialogButtonBox::Open);
				check(accept && waitFor([&] { return picker && edit && accept && edit->isVisible() && accept->isVisible() &&
					QFileInfo(picker->directory().absolutePath()).canonicalFilePath() == QFileInfo(file.absolutePath()).canonicalFilePath(); }),
					QString("graph chooser did not enter requested directory: %1").arg(path));
				edit->setFocus();
				edit->selectAll();
				for (const QChar ch : file.fileName())
				{
					const int key = ch.toUpper().unicode();
					QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, QString(ch));
					QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, QString(ch));
					qApp->sendEvent(edit.data(), &press);
					qApp->sendEvent(edit.data(), &release);
				}
				const bool ready = waitFor([&] {
					if (!picker || !accept || !accept->isEnabled())
						return false;
					const QStringList selected = picker->selectedFiles();
					return selected.size() == 1 && QFileInfo(selected.front()).fileName() == file.fileName() &&
						QFileInfo(selected.front()).absoluteDir().canonicalPath() == file.absoluteDir().canonicalPath();
				});
				check(picker && ready, QString("graph chooser selection not ready (%1): requested='%2' edit='%3' selected='%4' enabled=%5 directory='%6'")
					.arg(control, path, edit ? edit->text() : QString("closed"), picker ? picker->selectedFiles().join("|") : QString("closed"))
					.arg(accept && accept->isEnabled()).arg(picker ? picker->directory().absolutePath() : QString("closed")));
				std::fprintf(stderr, "shader file chooser %s selected='%s' enabled=%d\n",
					control, qPrintable(picker->selectedFiles().front()), int(accept->isEnabled()));
				std::fflush(stderr);
				auto accepted = std::make_shared<bool>(false);
				QObject::connect(picker.data(), &QFileDialog::accepted, dialog.data(), [accepted] { *accepted = true; });
				const QPoint point = accept->rect().center();
				QMouseEvent press(QEvent::MouseButtonPress, QPointF(point), QPointF(accept->mapTo(picker.data(), point)),
					QPointF(accept->mapToGlobal(point)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point), QPointF(accept->mapTo(picker, point)),
					QPointF(accept->mapToGlobal(point)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				qApp->sendEvent(accept.data(), &press);
				if (accept) qApp->sendEvent(accept.data(), &release);
				check(waitFor([&] { return *accepted && (!picker || !picker->isVisible()); }),
					QString("graph file chooser did not emit accepted (%1): %2").arg(control, status->text()));
				QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
			};
			const auto committed = timeline->materialGraph->serialized;
			const RealType reuseHistory = global::_app->history_amount;
			view->scene()->clearSelection();
			item(1, "node")->setSelected(true);
			setValue(0, "0.625");
			chooseFile("shaderSaveGraphFile", graphPath);
			check(status->text().contains("Scene unchanged") && timeline->materialGraph->serialized == committed &&
				global::_app->history_amount == reuseHistory, "saving draft applied it to the scene");
			QFile graphFile(graphPath);
			check(graphFile.open(QIODevice::ReadOnly), "graph snapshot file missing");
			const QByteArray graphBytes = graphFile.readAll();
			graphFile.close();
			QString graphFileError;
			auto savedDraft = MaterialGraph::ReadGraphFile(graphPath, graphFileError);
			check(savedDraft && savedDraft->compiled && savedDraft->serialized.toUtf8() == graphBytes &&
				savedDraft->serialized != committed, "saved draft was not canonical or ignored draft edits");
			chooseFile("shaderSaveGraphFile", graphPath);
			check(status->text().contains("Save graph:") && graphFile.open(QIODevice::ReadOnly), "overwrite was not rejected");
			check(graphFile.readAll() == graphBytes, "existing graph snapshot was replaced");
			graphFile.close();
			button("shaderLoadGraphFile");
			check(status->text().contains("Apply or discard") && !dialog->findChild<QFileDialog*>("shaderGraphFileDialog"),
				"loading a file did not protect unapplied draft");
			button("shaderApplyGraph");
			check(timeline->materialGraph->serialized == savedDraft->serialized &&
				global::_app->history_amount == reuseHistory + 1, "applying saved draft differs from snapshot");
			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph && global::_app->history_amount == reuseHistory + 2, "clear before graph import failed");
			chooseFile("shaderLoadGraphFile", graphPath);
			check(status->text().contains("Draft ready") && !timeline->materialGraph &&
				global::_app->history_amount == reuseHistory + 2, "loading graph applied it before Apply");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->serialized == savedDraft->serialized &&
				global::_app->history_amount == reuseHistory + 3, "loaded snapshot did not apply as one exact native history action");
			button("shaderApplyGraph");
			check(global::_app->history_amount == reuseHistory + 3, "loaded graph no-op added history");
			const QString badGraphPath = reuseFolder.filePath("malformed.migraph");
			QFile badGraph(badGraphPath);
			check(badGraph.open(QIODevice::WriteOnly) && badGraph.write("{broken") == 7, "could not write malformed fixture");
			badGraph.close();
			chooseFile("shaderLoadGraphFile", badGraphPath);
			check(status->text().contains("Load graph:") && timeline->materialGraph->serialized == savedDraft->serialized &&
				global::_app->history_amount == reuseHistory + 3, "invalid snapshot changed native graph or history");
			std::fprintf(stderr, "native shader graph snapshot file dialog and draft checks passed\n");

			const auto layoutText = timeline->materialGraph->serialized;
			const auto layoutHistory = global::_app->history_amount;
			const auto& layoutGraph = timeline->materialGraph->compiled->graph;
			item(1, "node")->setPos(-700, 400);
			view->scene()->clearSelection();
			item(1, "node")->setSelected(true);
			button("shaderArrangeGraph");
			QHash<MaterialGraph::NodeId, QPointF> arranged;
			for (const auto& node : layoutGraph.nodes)
			{
				auto* card = item(node.id, "node");
				arranged[node.id] = card->pos();
				for (const auto input : node.inputs)
					if (input)
						check(item(input, "node")->pos().x() < card->pos().x(), "arrange did not order dependencies");
				check(card->pos().x() < item(0, "node")->pos().x(), "material output not after nodes");
			}
			arranged[0] = item(0, "node")->pos();
			check(item(1, "node")->isSelected(), "arrange lost selected node");
			for (auto a = arranged.cbegin(); a != arranged.cend(); ++a)
				for (auto c = arranged.cbegin(); c != arranged.cend(); ++c)
					if (a.key() != c.key())
						check(!item(a.key(), "node")->sceneBoundingRect().intersects(item(c.key(), "node")->sceneBoundingRect()),
							"arrange produced overlapping nodes");
			item(1, "node")->setPos(900, -400);
			button("shaderArrangeGraph");
			for (auto a = arranged.cbegin(); a != arranged.cend(); ++a)
				check(item(a.key(), "node")->pos() == a.value(), "arrange is not repeatable");
			button("shaderFitGraph");
			for (auto a = arranged.cbegin(); a != arranged.cend(); ++a)
				check(view->viewport()->rect().adjusted(-1, -1, 1, 1).contains(
					view->mapFromScene(item(a.key(), "node")->sceneBoundingRect()).boundingRect()), "fit left a node offscreen");
			view->setTransform(QTransform::fromScale(.1, .1));
			const QPoint center = view->viewport()->rect().center();
			QWheelEvent zoom(QPointF(center), QPointF(view->viewport()->mapToGlobal(center)), QPoint(),
				QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
			qApp->sendEvent(view->viewport(), &zoom);
			check(view->transform().m11() > .1, "wheel cannot zoom back in after fitting large graph");
			button("shaderFitGraph");
			button("shaderApplyGraph");
			check(timeline->materialGraph->serialized == layoutText &&
				global::_app->history_amount == layoutHistory, "view-only actions modified graph or history");
			add(MaterialGraph::Op::Add);
			const auto incompleteStatus = status->text();
			button("shaderArrangeGraph");
			button("shaderFitGraph");
			check(status->text() == incompleteStatus && timeline->materialGraph->serialized == layoutText &&
				global::_app->history_amount == layoutHistory, "arrange/fit altered incomplete draft or history");
			button("shaderApplyGraph");
			check(timeline->materialGraph->serialized == layoutText &&
				global::_app->history_amount == layoutHistory, "incomplete arranged draft applied");
			button("shaderReloadGraph");
			std::fprintf(stderr, "native shader graph arrange and fit checks passed\n");

			const auto duplicateText = timeline->materialGraph->serialized;
			const auto duplicateOutputs = MaterialGraph::OutputJson(*timeline->materialGraph->compiled);
			const auto duplicateHistory = global::_app->history_amount;
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			item(6, "node")->setSelected(true);
			button("shaderDuplicateNodes");
			check(item(11, "node")->isSelected() && item(12, "node")->isSelected() &&
				!item(3, "node")->isSelected() && !item(6, "node")->isSelected(), "node duplicate selection failed");
			check(item(11, "node")->pos() - item(3, "node")->pos() ==
				item(12, "node")->pos() - item(6, "node")->pos(), "node clone group lost relative positions");
			check(timeline->materialGraph->serialized == duplicateText &&
				global::_app->history_amount == duplicateHistory, "duplicating a draft changed native scene");
			button("shaderApplyGraph");
			const auto& duplicateCompilation = *timeline->materialGraph->compiled;
			check(duplicateCompilation.graph.nodes.size() == 12 &&
				duplicateCompilation.graph.nodes[10].id == 11 && duplicateCompilation.graph.nodes[11].id == 12 &&
				duplicateCompilation.graph.nodes[10].inputs == std::array<MaterialGraph::NodeId,3>{1,0,0} &&
				duplicateCompilation.graph.nodes[11].inputs == std::array<MaterialGraph::NodeId,3>{5,11,4} &&
				MaterialGraph::OutputJson(duplicateCompilation) == duplicateOutputs &&
				global::_app->history_amount == duplicateHistory + 1, "native node clone inputs, outputs or history differ");
			button("shaderReloadGraph");
			button("shaderApplyGraph");
			check(global::_app->history_amount == duplicateHistory + 1, "node clone reload/no-op added history");
			add(MaterialGraph::Op::Add);
			button("shaderDuplicateNodes");
			check(status->text().startsWith("Duplicate:") && global::_app->history_amount == duplicateHistory + 1,
				"invalid graph draft was duplicated or changed scene");
			button("shaderReloadGraph");
			std::fprintf(stderr, "native shader graph duplicate node group checks passed\n");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V7 setup clear failed");
			const auto hsvHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Color);
			setValue(0, "1"); setValue(1, "0"); setValue(2, "0");
			add(MaterialGraph::Op::Scalar);
			setValue(0, "0.25");
			add(MaterialGraph::Op::HueShift);
			pin(2, "output");
			pin(3, "input", 0);
			check(status->text().contains("types do not match"), "HSV RGB pin accepted scalar");
			pin(1, "output");
			pin(3, "input", 0);
			pin(1, "output");
			pin(3, "input", 1);
			check(status->text().contains("types do not match"), "HSV turns pin accepted RGB");
			pin(2, "output");
			pin(3, "input", 1);
			add(MaterialGraph::Op::Scalar);
			setValue(0, "0.5");
			add(MaterialGraph::Op::HsvSaturation);
			pin(3, "output");
			pin(5, "input", 0);
			pin(4, "output");
			pin(5, "input", 1);
			pin(5, "output");
			pin(0, "input", int(MaterialGraph::Socket::Roughness));
			check(status->text().contains("types do not match"), "HSV RGB output accepted by scalar socket");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(!timeline->materialGraph && global::_app->history_amount == hsvHistory, "V7 draft mutated scene");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 7 &&
				timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Tint)]->data ==
					std::array<double,3>{.75,1,.5} &&
				global::_app->history_amount == hsvHistory + 1, "V7 native HSV graph Apply failed");
			button("shaderReloadGraph");
			button("shaderApplyGraph");
			check(global::_app->history_amount == hsvHistory + 1, "V7 reload/no-op added history");
			std::fprintf(stderr, "native V7 shader HSV pins and graph checks passed\n");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V8 setup clear failed");
			const auto stripeHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Color);
			setValue(0, "1"); setValue(1, "0"); setValue(2, "0");
			add(MaterialGraph::Op::Color);
			setValue(0, "0"); setValue(1, "1"); setValue(2, "1");
			const int stripeIndex = type->findText("uv_stripes");
			check(stripeIndex >= 0, "UV stripes missing from palette");
			type->setCurrentIndex(stripeIndex);
			button("shaderAddNode");
			auto* stripeAxis = dialog->findChild<QComboBox*>("shaderGradientAxis");
			auto* stripeCells = dialog->findChild<QSpinBox*>("shaderGradientSteps");
			check(stripeAxis && stripeCells && stripeCells->minimum() == 1 && stripeCells->maximum() == 64,
				"incorrect stripes inspector bounds");
			stripeAxis->setCurrentIndex(stripeAxis->findText("v"));
			stripeCells->setValue(3);
			pin(1, "output"); pin(3, "input", 0);
			pin(2, "output"); pin(3, "input", 1);
			pin(3, "output"); pin(0, "input", int(MaterialGraph::Socket::Tint));
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				timeline->materialGraph->compiled->gradient && timeline->materialGraph->compiled->gradient->pattern ==
					MaterialGraph::GradientPattern::Stripes &&
				timeline->materialGraph->compiled->gradient->axis == MaterialGraph::GradientAxis::V &&
				timeline->materialGraph->compiled->gradient->steps == 3 &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 8 &&
				global::_app->history_amount == stripeHistory + 1, "V8 native stripes Apply failed");
			button("shaderReloadGraph");
			view->scene()->clearSelection();
			item(3, "node")->setSelected(true);
			check(stripeCells->value() == 3 && stripeAxis->currentText() == "v", "stripes reload lost metadata");
			button("shaderApplyGraph");
			check(global::_app->history_amount == stripeHistory + 1, "stripes no-op added history");
			std::fprintf(stderr, "native V8 shader UV stripes pins and graph checks passed\n");

			button("shaderClearGraph");
			button("shaderApplyGraph");
			check(!timeline->materialGraph, "V9 setup clear failed");
			const auto temperatureHistory = global::_app->history_amount;
			add(MaterialGraph::Op::Color);
			setValue(0, "1"); setValue(1, "1"); setValue(2, "1");
			add(MaterialGraph::Op::Scalar);
			setValue(0, "3200");
			add(MaterialGraph::Op::ColorTemperature);
			pin(1, "output"); pin(3, "input", 0);
			check(status->text().contains("types do not match"), "kelvin input accepted RGB");
			pin(2, "output"); pin(3, "input", 0);
			pin(3, "output"); pin(0, "input", int(MaterialGraph::Socket::Metallic));
			check(status->text().contains("types do not match"), "kelvin RGB output accepted scalar socket");
			pin(0, "input", int(MaterialGraph::Socket::Tint));
			check(!timeline->materialGraph && global::_app->history_amount == temperatureHistory, "V9 draft changed scene");
			button("shaderApplyGraph");
			check(timeline->materialGraph && timeline->materialGraph->compiled &&
				MaterialGraph::GraphJson(*timeline->materialGraph->compiled)["version"].toInt() == 9 &&
				timeline->materialGraph->compiled->outputs[std::size_t(MaterialGraph::Socket::Tint)]->data ==
					std::array<double,3>{1,141.0/255.0,50.0/255.0} &&
				global::_app->history_amount == temperatureHistory + 1, "V9 native color temperature Apply failed");
			button("shaderReloadGraph");
			button("shaderApplyGraph");
			check(global::_app->history_amount == temperatureHistory + 1, "V9 reload/no-op added history");
			std::fprintf(stderr, "native V9 shader color temperature pins and graph checks passed\n");

			const QString future = "{\"version\":99,\"nodes\":[],\"outputs\":{}}";
			MaterialGraph::Load(timeline, StringType(future));
			button("shaderReloadGraph");
			check(!dialog->findChild<QPushButton*>("shaderAddNode")->isEnabled() &&
				!dialog->findChild<QPushButton*>("shaderDuplicateNodes")->isEnabled() &&
				!dialog->findChild<QPushButton*>("shaderClearGraph")->isEnabled() &&
				!dialog->findChild<QPushButton*>("shaderApplyGraph")->isEnabled() &&
				!dialog->findChild<QPushButton*>("shaderLoadGraphFile")->isEnabled() &&
				!dialog->findChild<QPushButton*>("shaderSaveGraphFile")->isEnabled() &&
				timeline->materialGraph && timeline->materialGraph->serialized == future &&
				!timeline->materialGraph->compiled, "unsupported graph was editable or lost");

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
