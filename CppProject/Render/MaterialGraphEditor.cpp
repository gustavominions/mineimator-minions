#include "Render/MaterialGraphEditor.hpp"
#include "Render/MaterialPresetLibrary.hpp"
#include "Render/MaterialGraphScene.hpp"
#include "Render/MaterialGraphLayout.hpp"
#include "Render/MaterialGraphEdit.hpp"
#include "AppHandler.hpp"
#include "AppWindow.hpp"

#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointer>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace CppProject::MaterialGraph
{
	namespace
	{
		const QColor Background(29, 31, 36);
		const QColor Card(48, 52, 61);
		const QColor TextColor(230, 233, 240);
		const QColor ScalarColor(120, 192, 221);
		const QColor RgbColor(227, 174, 83);
		const QColor UnknownColor(154, 161, 177);
		constexpr qreal Width = 180;
		constexpr qreal PinSize = 12;
		constexpr int CheckerPalette = int(OpNames.size());
		constexpr int StripePalette = CheckerPalette + 1;

		class Canvas : public QGraphicsView
		{
		public:
			using QGraphicsView::QGraphicsView;
		protected:
			void wheelEvent(QWheelEvent* event) override
			{
				if (!event->angleDelta().y())
				{
					QGraphicsView::wheelEvent(event);
					return;
				}
				const qreal current = transform().m11();
				const qreal factor = event->angleDelta().y() > 0 ? 1.12 : 1.0 / 1.12;
				const qreal next = std::clamp(current * factor, std::min<qreal>(.25, current), qreal(3));
				if (next != current)
					scale(next / current, next / current);
				event->accept();
			}
		};

		class NodeCard : public QGraphicsRectItem
		{
		public:
			NodeCard(NodeId id, const QRectF& rect) : QGraphicsRectItem(rect)
			{
				setData(0, quint32(id));
				setData(1, "node");
				setBrush(Card);
				setPen(QPen(QColor(83, 91, 108), 1.2));
				setFlags(ItemIsMovable | ItemIsSelectable | ItemSendsGeometryChanges);
			}
			std::function<void()> moved;
		protected:
			QVariant itemChange(GraphicsItemChange change, const QVariant& value) override
			{
				if (change == ItemPositionHasChanged && moved)
					moved();
				return QGraphicsRectItem::itemChange(change, value);
			}
		};

		class Pin : public QGraphicsEllipseItem
		{
		public:
			Pin(NodeCard* parent, NodeId id, int index, bool output, QPointF pos, QColor color)
				: QGraphicsEllipseItem(-PinSize / 2, -PinSize / 2, PinSize, PinSize, parent)
			{
				setData(0, quint32(id));
				setData(1, output ? "output" : "input");
				setData(2, index);
				setPos(pos);
				setBrush(color);
				setPen(QPen(Background, 1.2));
				setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
				setCursor(Qt::PointingHandCursor);
				setZValue(2);
			}
			std::function<void(Qt::MouseButton)> clicked;
		protected:
			void mousePressEvent(QGraphicsSceneMouseEvent* event) override
			{
				if (clicked)
					clicked(event->button());
				event->accept();
			}
		};

		class Editor : public QDialog
		{
		public:
			Editor(obj_timeline* timeline, QWidget* parent)
				: QDialog(parent), targetId(timeline->id), targetSaveId(timeline->save_id.ToStr().QStr())
			{
				setWindowTitle("Shader nodes: " + timeline->display_name.ToStr().QStr());
				setAttribute(Qt::WA_DeleteOnClose);
				setModal(false);
				resize(920, 620);

				auto* layout = new QVBoxLayout(this);
				auto* tools = new QHBoxLayout;
				opBox = new QComboBox;
				opBox->setObjectName("shaderNodeType");
				for (std::size_t i = 0; i < OpNames.size(); ++i)
					opBox->addItem(QString::fromLatin1(OpNames[i]), int(i));
				opBox->addItem("uv_checker", CheckerPalette);
				opBox->addItem("uv_stripes", StripePalette);
				tools->addWidget(opBox);
				auto button = [](const QString& label, const QString& name) {
					auto* item = new QPushButton(label);
					item->setObjectName(name);
					return item;
				};
				auto* add = addButton = button("Add node", "shaderAddNode");
				auto* remove = removeButton = button("Delete selected", "shaderDeleteNode");
				auto* duplicate = duplicateButton = button("Duplicate selected", "shaderDuplicateNodes");
				auto* searchBox = new QLineEdit;
				searchBox->setObjectName("shaderNodeSearch");
				searchBox->setPlaceholderText("Filter nodes...");
				searchBox->setMaximumWidth(140);
				connect(searchBox, &QLineEdit::textChanged, this, [this](const QString& query) {
					const QString q = query.trimmed().toLower();
					for (auto it = cards.constBegin(); it != cards.constEnd(); ++it)
					{
						const Node* n = Find(it.key());
						const bool match = q.isEmpty() || (n && NodeName(*n).toLower().contains(q));
						it.value()->setOpacity(match ? 1.0 : 0.25);
					}
				});
				auto* presetCombo = new QComboBox;
				presetCombo->setObjectName("shaderPresetCombo");
				for (const auto& p : BuiltinMaterialPresets())
					presetCombo->addItem(QString::fromLatin1(p.name), QString::fromLatin1(p.id));
				auto* loadPreset = button("Load preset", "shaderLoadPreset");
				connect(loadPreset, &QPushButton::clicked, this, [this, presetCombo] {
					if (unavailable) return;
					const auto* p = FindMaterialPreset(presetCombo->currentData().toString());
					if (!p) return;
					auto doc = LoadDocument(QString::fromLatin1(p->graphJson));
					if (!doc || !doc->compiled) return;
					UseDocument(doc);
					pending = 0;
					clearRequested = false;
					dirty = doc->serialized != base;
					Rebuild(false);
					Validation();
				});
				auto* clear = clearButton = button("Clear graph", "shaderClearGraph");
				auto* reload = button("Discard / reload", "shaderReloadGraph");
				auto* discard = button("Discard / close", "shaderDiscardGraph");
				auto* apply = applyButton = button("Apply", "shaderApplyGraph");
				tools->addWidget(add);
				tools->addWidget(remove);
				tools->addWidget(duplicate);
				tools->addWidget(searchBox);
				tools->addWidget(presetCombo);
				tools->addWidget(loadPreset);
				tools->addStretch();
				tools->addWidget(clear);
				tools->addWidget(reload);
				tools->addWidget(discard);
				tools->addWidget(apply);
				layout->addLayout(tools);

				scene = new QGraphicsScene(this);
				scene->setBackgroundBrush(Background);
				view = new Canvas(scene);
				view->setObjectName("shaderCanvas");
				view->setRenderHint(QPainter::Antialiasing);
				view->setDragMode(QGraphicsView::ScrollHandDrag);
				view->setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
				auto* content = new QHBoxLayout;
				content->addWidget(view, 1);
				auto* inspector = new QWidget;
				inspector->setMinimumWidth(180);
				auto* form = new QFormLayout(inspector);
				selectedLabel = new QLabel("No node selected");
				form->addRow(selectedLabel);
				for (int i = 0; i < 3; ++i)
				{
					fields[i] = new QLineEdit;
					fields[i]->setObjectName(QString("shaderValue%1").arg(i));
					fieldLabels[i] = new QLabel;
					form->addRow(fieldLabels[i], fields[i]);
					connect(fields[i], &QLineEdit::textEdited, this, [this, i] { EditConstant(i, false); });
					connect(fields[i], &QLineEdit::editingFinished, this, [this, i] { EditConstant(i, true); });
				}
				checkerCellsLabel = new QLabel("Cells");
				checkerCellsBox = new QSpinBox;
				checkerCellsBox->setObjectName("shaderCheckerCells");
				checkerCellsBox->setRange(1, int(MaxCheckerCells));
				form->addRow(checkerCellsLabel, checkerCellsBox);
				connect(checkerCellsBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
					if (unavailable || !checkerMask || inspected != checkerMask || checkerCells == NodeId(value))
						return;
					checkerCells = NodeId(value);
					if (auto* node = Find(checkerMask))
						RefreshConstant(*node);
					dirty = true;
					clearRequested = false;
					Validation();
				});
				gradientAxisLabel = new QLabel("Axis");
				gradientAxisBox = new QComboBox;
				gradientAxisBox->setObjectName("shaderGradientAxis");
				gradientAxisBox->addItem("u", int(GradientAxis::U));
				gradientAxisBox->addItem("v", int(GradientAxis::V));
				form->addRow(gradientAxisLabel, gradientAxisBox);
				gradientStepsLabel = new QLabel("Steps");
				gradientStepsBox = new QSpinBox;
				gradientStepsBox->setObjectName("shaderGradientSteps");
				gradientStepsBox->setRange(2, int(MaxGradientSteps));
				form->addRow(gradientStepsLabel, gradientStepsBox);
				connect(gradientAxisBox, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
					if (unavailable || !gradientNode || inspected != gradientNode || index < 0)
						return;
					const auto axis = static_cast<GradientAxis>(gradientAxisBox->itemData(index).toInt());
					if (gradientAxis == axis)
						return;
					gradientAxis = axis;
					dirty = true;
					clearRequested = false;
					Validation();
				});
				connect(gradientStepsBox, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
					if (unavailable || !gradientNode || inspected != gradientNode || gradientSteps == NodeId(value))
						return;
					gradientSteps = NodeId(value);
					dirty = true;
					clearRequested = false;
					Validation();
				});
				colorButton = button("Choose color", "shaderChooseColor");
				form->addRow(colorButton);
				loadButton = button("Load graph...", "shaderLoadGraphFile");
				saveButton = button("Save draft...", "shaderSaveGraphFile");
				form->addRow(loadButton);
				form->addRow(saveButton);
				auto* arrange = button("Arrange nodes", "shaderArrangeGraph");
				auto* fit = button("Fit graph", "shaderFitGraph");
				form->addRow(arrange);
				form->addRow(fit);
				connect(arrange, &QPushButton::clicked, this, [this] { Arrange(); });
				connect(fit, &QPushButton::clicked, this, [this] { Fit(); });
				auto* help = new QLabel("Click an output pin, then an input pin. Right-click an input to disconnect. Drag cards to arrange and scroll to zoom. Arrange nodes and Fit graph only change the canvas.");
				help->setWordWrap(true);
				form->addRow(help);
				content->addWidget(inspector);
				layout->addLayout(content, 1);
				status = new QLabel;
				status->setObjectName("shaderGraphStatus");
				status->setWordWrap(true);
				layout->addWidget(status);

				connect(add, &QPushButton::clicked, this, [this] { AddNode(); });
				connect(remove, &QPushButton::clicked, this, [this] { RemoveSelected(); });
				connect(duplicate, &QPushButton::clicked, this, [this] { DuplicateSelected(); });
				connect(clear, &QPushButton::clicked, this, [this] {
					if (unavailable)
						return;
					draft = Graph{};
					checkerMask = checkerCells = gradientNode = gradientSteps = 0;
					gradientAxis = GradientAxis::U;
					pending = 0;
					clearRequested = true;
					dirty = true;
					Rebuild();
					Status("Apply to remove the material graph.");
				});
				connect(reload, &QPushButton::clicked, this, [this] { Reload(); });
				connect(discard, &QPushButton::clicked, this, [this] { ForceClose(); });
				connect(apply, &QPushButton::clicked, this, [this] { ApplyDraft(); });
				connect(colorButton, &QPushButton::clicked, this, [this] { ChooseColor(); });
				connect(loadButton, &QPushButton::clicked, this, [this] { LoadGraphFile(); });
				connect(saveButton, &QPushButton::clicked, this, [this] { SaveGraphFile(); });
				connect(scene, &QGraphicsScene::selectionChanged, this, [this] {
					if (!rebuilding)
						Inspector();
				});
				auto* shortcut = new QShortcut(QKeySequence(Qt::Key_Delete), view);
				shortcut->setContext(Qt::WidgetShortcut);
				connect(shortcut, &QShortcut::activated, this, [this] { RemoveSelected(); });
				Reload();
			}

			~Editor() override
			{
				rebuilding = true;
				disconnect(scene, nullptr, this, nullptr);
				scene->clear();
			}

			IntType TargetId() const { return targetId; }
			void ForceClose() { forced = true; close(); }

		protected:
			void closeEvent(QCloseEvent* event) override
			{
				if (forced || !dirty)
					event->accept();
				else
				{
					Status("Apply or choose Discard / close before closing.");
					event->ignore();
				}
			}

		private:
			struct Ports
			{
				std::array<Pin*, 4> inputs{};
				Pin* output = nullptr;
			};

			obj_timeline* Target() const
			{
				auto* timeline = ObjTypeOpt(obj_timeline, targetId);
				return timeline && timeline->save_id.ToStr().QStr() == targetSaveId && Supports(timeline) ? timeline : nullptr;
			}
			QString CurrentText(const obj_timeline* timeline) const
			{
				return timeline->materialGraph ? timeline->materialGraph->serialized : QString();
			}
			Node* Find(NodeId id)
			{
				auto it = std::find_if(draft.nodes.begin(), draft.nodes.end(), [id](const Node& node) { return node.id == id; });
				return it == draft.nodes.end() ? nullptr : &*it;
			}
			Node* Selected()
			{
				for (auto* item : scene->selectedItems())
					if (item->data(1).toString() == "node")
						if (auto* node = Find(item->data(0).toUInt()))
							return node;
				return nullptr;
			}
			void Status(const QString& text)
			{
				status->setText(text);
			}
			void Validation()
			{
				Compiled result;
				QString error;
				if (!CompileDocumentGraph(draft, checkerMask, checkerCells, result, error, gradientNode, gradientAxis, gradientSteps, gradientPattern))
					Status("Draft: " + error);
				else
					Status(dirty ? "Draft ready. Apply to update the scene." : "Graph is up to date.");
			}
			void UseDocument(const std::shared_ptr<const Document>& document)
			{
				draft = document && document->compiled ? document->compiled->graph : Graph{};
				checkerMask = checkerCells = gradientNode = gradientSteps = 0;
				gradientAxis = GradientAxis::U;
				if (document && document->compiled && document->compiled->checker)
				{
					checkerMask = document->compiled->checker->mask;
					checkerCells = document->compiled->checker->cells;
				}
				if (document && document->compiled && document->compiled->gradient)
				{
					gradientNode = document->compiled->gradient->node;
					gradientAxis = document->compiled->gradient->axis;
					gradientSteps = document->compiled->gradient->steps;
					gradientPattern = document->compiled->gradient->pattern;
				}
			}
			void Reload()
			{
				auto* timeline = Target();
				if (!timeline)
				{
					Status("The target shape no longer exists.");
					return;
				}
				base = CurrentText(timeline);
				const auto& document = timeline->materialGraph;
				unavailable = document && !document->compiled;
				UseDocument(document);
				addButton->setEnabled(!unavailable);
				removeButton->setEnabled(!unavailable);
				duplicateButton->setEnabled(!unavailable);
				clearButton->setEnabled(!unavailable);
				applyButton->setEnabled(!unavailable);
				loadButton->setEnabled(!unavailable);
				saveButton->setEnabled(!unavailable);
				positions.clear();
				pending = 0;
				dirty = false;
				clearRequested = false;
				Rebuild();
				if (timeline->materialGraph && !timeline->materialGraph->compiled)
					Status("Saved graph unavailable: " + timeline->materialGraph->error + ". This editor cannot modify the saved graph.");
				else
					Validation();
			}
			std::shared_ptr<const Document> DraftDocument(QString& error)
			{
				if (clearRequested)
				{
					error = "No graph to save.";
					return nullptr;
				}
				Compiled compiled;
				if (!CompileDocumentGraph(draft, checkerMask, checkerCells, compiled, error, gradientNode, gradientAxis, gradientSteps, gradientPattern))
					return nullptr;
				return MakeDocument(std::move(compiled));
			}
			void ChooseGraphFile(bool save, std::function<void(const QString&)> accepted)
			{
				auto* picker = new QFileDialog(this);
				picker->setObjectName("shaderGraphFileDialog");
				picker->setAttribute(Qt::WA_DeleteOnClose);
				picker->setOption(QFileDialog::DontUseNativeDialog, true);
				picker->setWindowTitle(save ? "Save material graph" : "Load material graph");
				picker->setNameFilter("Material graph (*.migraph)");
				picker->setAcceptMode(save ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
				picker->setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
				if (save)
				{
					picker->setDefaultSuffix("migraph");
					picker->setOption(QFileDialog::DontConfirmOverwrite, true);
				}
				connect(picker, &QFileDialog::accepted, this, [picker, accepted = std::move(accepted)] {
					const QString path = picker->selectedFiles().value(0);
					if (!path.isEmpty())
						accepted(path);
				});
				static_cast<QDialog*>(picker)->open();
			}
			void SaveGraphFile()
			{
				if (unavailable || !Target())
					return;
				QString error;
				auto document = DraftDocument(error);
				if (!document)
				{
					Status("Draft: " + error);
					return;
				}
				ChooseGraphFile(true, [this, document](const QString& path) {
					QString written, error;
					if (!WriteGraphFile(path, document, written, error))
						Status("Save graph: " + error);
					else
						Status("Saved graph file. Scene unchanged.");
				});
			}
			void LoadGraphFile()
			{
				if (unavailable || !Target())
					return;
				if (dirty)
				{
					Status("Apply or discard the current draft before loading a graph.");
					return;
				}
				ChooseGraphFile(false, [this](const QString& path) {
					auto* timeline = Target();
					if (!timeline || unavailable || dirty || CurrentText(timeline) != base)
					{
						Status("Material changed elsewhere. Reload before loading.");
						return;
					}
					QString error;
					const auto document = ReadGraphFile(path, error);
					if (!document)
					{
						Status("Load graph: " + error);
						return;
					}
					UseDocument(document);
					pending = 0;
					clearRequested = false;
					dirty = document->serialized != base;
					Rebuild(false);
					Validation();
				});
			}
			std::optional<Type> OutputType(NodeId id, unsigned depth = 0)
			{
				if (depth >= MaxNodes)
					return {};
				const Node* node = Find(id);
				if (!node)
					return {};
				if (node->op == Op::Scalar || ChannelExtract(node->op) || RangeMath(node->op) || NoiseMath(node->op))
					return Type::Scalar;
				if (node->op == Op::Color || node->op == Op::ScaleColor || node->op == Op::Gradient || node->op == Op::CombineRgb || HsvMath(node->op) || node->op == Op::ColorTemperature || BlendMath(node->op))
					return Type::Color;
				return OutputType(node->inputs[0], depth + 1);
			}
			std::optional<Type> Expected(NodeId target, int index)
			{
				if (!target)
					return index == int(Socket::Tint) ? Type::Color : Type::Scalar;
				const Node* node = Find(target);
				if (!node)
					return {};
				if (node->op == Op::Gradient || ChannelExtract(node->op) || BlendMath(node->op))
					return Type::Color;
				if (node->op == Op::CombineRgb || RangeMath(node->op) || node->op == Op::ColorTemperature || NoiseMath(node->op))
					return Type::Scalar;
				if (node->op == Op::ScaleColor || HsvMath(node->op))
					return index == 0 ? Type::Color : Type::Scalar;
				if (node->op == Op::Mix && index == 2)
					return Type::Scalar;
				if (Arity(node->op) == 1)
					return {};
				return OutputType(node->inputs[index == 0 ? 1 : 0]);
			}
			QColor PinColor(std::optional<Type> type)
			{
				return !type ? UnknownColor : *type == Type::Color ? RgbColor : ScalarColor;
			}
			bool Depends(NodeId source, NodeId target, QSet<NodeId>& visited)
			{
				if (source == target)
					return true;
				if (!source || visited.contains(source))
					return false;
				visited.insert(source);
				const Node* node = Find(source);
				if (!node)
					return false;
				for (int i = 0; i < Arity(node->op); ++i)
					if (Depends(node->inputs[i], target, visited))
						return true;
				return false;
			}
			void ConnectInput(NodeId target, int index, Qt::MouseButton button)
			{
				NodeId* destination = nullptr;
				if (!target)
					destination = &draft.outputs[std::size_t(index)];
				else if (auto* node = Find(target))
					destination = &node->inputs[std::size_t(index)];
				if (!destination)
					return;
				if (button == Qt::RightButton)
				{
					if (*destination)
					{
						*destination = 0;
						dirty = true;
						clearRequested = false;
						RefreshWires();
						Validation();
					}
					return;
				}
				if (!pending)
				{
					Status("Choose an output pin first.");
					return;
				}
				if (pending == gradientNode && gradientNode && (target || index != int(Socket::Tint)))
				{
					Status("UV gradient must connect directly to tint.");
					return;
				}
				QSet<NodeId> visited;
				if (target && Depends(pending, target, visited))
				{
					Status("This connection would create a cycle.");
					return;
				}
				const auto actual = OutputType(pending);
				const auto expected = Expected(target, index);
				if (actual && expected && *actual != *expected)
				{
					Status("Socket types do not match.");
					return;
				}
				if (*destination != pending)
				{
					*destination = pending;
					dirty = true;
					clearRequested = false;
				}
				pending = 0;
				RefreshWires();
				Validation();
			}
			QGraphicsSimpleTextItem* Label(NodeCard* card, const QString& text, qreal x, qreal y)
			{
				auto* label = new QGraphicsSimpleTextItem(text, card);
				label->setPos(x, y);
				label->setBrush(TextColor);
				label->setAcceptedMouseButtons(Qt::NoButton);
				return label;
			}
			QString NodeName(const Node& node) const
			{
				return node.id == checkerMask ? QString("uv_checker") :
					node.id == gradientNode && gradientPattern == GradientPattern::Stripes ? QString("uv_stripes") :
					QString::fromLatin1(OpNames[std::size_t(node.op)]);
			}
			QString ConstantText(const Node& node) const
			{
				if (node.id == checkerMask)
					return QString("%1 cells").arg(checkerCells);
				if (node.op == Op::Scalar)
					return QString::number(node.constant[0], 'g', 6);
				return QString("%1, %2, %3").arg(node.constant[0], 0, 'g', 4).arg(node.constant[1], 0, 'g', 4).arg(node.constant[2], 0, 'g', 4);
			}
			void RefreshConstant(const Node& node)
			{
				if (auto* label = constantLabels.value(node.id, nullptr))
					label->setText(ConstantText(node));
			}
			void Rebuild(bool preservePositions = true)
			{
				rebuilding = true;
				if (preservePositions)
				{
					for (auto it = cards.begin(); it != cards.end(); ++it)
						positions[it.key()] = it.value()->pos();
				}
				else
					positions.clear();
				scene->clear();
				cards.clear();
				ports.clear();
				constantLabels.clear();
				wires.clear();

				int i = 0;
				for (const Node& node : draft.nodes)
				{
					const int arity = Arity(node.op);
					auto* card = new NodeCard(node.id, QRectF(0, 0, Width, 68 + qMax(0, arity - 1) * 24));
					scene->addItem(card);
					cards[node.id] = card;
					card->setPos(positions.value(node.id, QPointF((i % 3) * 240, (i / 3) * 150)));
					++i;
					Label(card, QString("%1  #%2").arg(NodeName(node)).arg(node.id), 10, 8);
					for (int k = 0; k < arity; ++k)
					{
						const QString inputName = node.op == Op::CombineRgb ? QString("rgb").mid(k, 1) :
							ChannelExtract(node.op) ? "rgb" : node.op == Op::Gradient ? (k == 0 ? "low" : "high") :
							RangeMath(node.op) ? (k == 0 ? "value" : node.op == Op::Step ? "edge" : k == 1 ? "low" : "high") :
							HsvMath(node.op) ? (k == 0 ? "rgb" : node.op == Op::HueShift ? "turns" : "factor") :
							node.op == Op::ColorTemperature ? "kelvin" :
							NoiseMath(node.op) ? (k == 0 ? "x" : k == 1 ? "y" : node.op == Op::ValueNoise ? "seed" : "lacunarity") :
							node.op == Op::Power ? (k == 0 ? "base" : "exp") :
							node.op == Op::Mix && k == 2 ? "factor" :
							node.op == Op::ScaleColor && k == 1 ? "factor" :
							Arity(node.op) == 1 ? "value" : k == 0 ? "a" : "b";
						Label(card, inputName, 13, 37 + k * 24);
						auto* pin = new Pin(card, node.id, k, false, QPointF(0, 45 + k * 24), PinColor(Expected(node.id, k)));
						pin->clicked = [this, id = node.id, k](Qt::MouseButton button) { ConnectInput(id, k, button); };
						ports[node.id].inputs[k] = pin;
					}
					if (!arity)
						constantLabels[node.id] = Label(card, ConstantText(node), 10, 37);
					Label(card, "out", Width - 38, 37);
					auto* out = new Pin(card, node.id, 0, true, QPointF(Width, 45), PinColor(OutputType(node.id)));
					out->clicked = [this, id = node.id](Qt::MouseButton button) {
						if (button == Qt::LeftButton)
						{
							pending = id;
							Status(QString("Connect output of node %1 to an input.").arg(id));
							RefreshWires();
						}
					};
					ports[node.id].output = out;
					card->moved = [this] { if (!rebuilding) RefreshWires(); };
				}

				auto* output = new NodeCard(0, QRectF(0, 0, Width, 150));
				output->setFlag(QGraphicsItem::ItemIsSelectable, false);
				scene->addItem(output);
				cards[0] = output;
				output->setPos(positions.value(0, QPointF(760, 0)));
				Label(output, "Material output", 10, 8);
				for (int k = 0; k < int(SocketCount); ++k)
				{
					Label(output, QString::fromLatin1(SocketNames[std::size_t(k)]), 13, 37 + k * 24);
					auto* pin = new Pin(output, 0, k, false, QPointF(0, 45 + k * 24), PinColor(Expected(0, k)));
					pin->clicked = [this, k](Qt::MouseButton button) { ConnectInput(0, k, button); };
					ports[0].inputs[k] = pin;
				}
				output->moved = [this] { if (!rebuilding) RefreshWires(); };
				rebuilding = false;
				RefreshWires();
				Inspector();
				scene->setSceneRect(scene->itemsBoundingRect().adjusted(-180, -120, 180, 120));
			}
			void Fit()
			{
				const QRectF bounds = scene->itemsBoundingRect();
				if (bounds.isEmpty())
					return;
				scene->setSceneRect(bounds.adjusted(-180, -120, 180, 120));
				view->fitInView(bounds.adjusted(-24, -24, 24, 24), Qt::KeepAspectRatio);
				const qreal scale = view->transform().m11();
				if (scale > 3)
					view->scale(3 / scale, 3 / scale);
				view->centerOn(bounds.center());
			}
			void Arrange()
			{
				const auto layout = ArrangeGraph(draft);
				if (layout.empty())
					return;
				rebuilding = true;
				for (const auto& slot : layout)
					if (auto* card = cards.value(slot.id, nullptr))
					{
						const QPointF pos(qreal(slot.column) * 240, qreal(slot.row) * 170);
						card->setPos(pos);
						positions[slot.id] = pos;
					}
				rebuilding = false;
				RefreshWires();
				scene->setSceneRect(scene->itemsBoundingRect().adjusted(-180, -120, 180, 120));
			}
			void RefreshWires()
			{
				for (auto* wire : wires)
					delete wire;
				wires.clear();
				auto line = [&](NodeId source, NodeId target, int index) {
					if (!source || !ports.contains(source) || !ports.contains(target))
						return;
					auto* from = ports[source].output;
					auto* to = ports[target].inputs[index];
					if (!from || !to)
						return;
					const QPointF a = from->scenePos(), b = to->scenePos();
					const qreal d = qMax<qreal>(45, std::abs(b.x() - a.x()) * .55);
					QPainterPath path(a);
					path.cubicTo(a + QPointF(d, 0), b - QPointF(d, 0), b);
					auto* item = scene->addPath(path, QPen(PinColor(OutputType(source)), 2.0));
					item->setZValue(-1);
					item->setAcceptedMouseButtons(Qt::NoButton);
					wires.append(item);
				};
				for (const Node& node : draft.nodes)
				{
					if (ports.contains(node.id))
					{
						auto& pins = ports[node.id];
						pins.output->setBrush(PinColor(OutputType(node.id)));
						pins.output->setPen(QPen(pending == node.id ? QColor(Qt::white) : Background, pending == node.id ? 2.0 : 1.2));
						for (int i = 0; i < Arity(node.op); ++i)
						{
							pins.inputs[i]->setBrush(PinColor(Expected(node.id, i)));
							line(node.inputs[i], node.id, i);
						}
					}
				}
				for (int i = 0; i < int(SocketCount); ++i)
					line(draft.outputs[std::size_t(i)], 0, i);
			}
			void AddNode()
			{
				if (unavailable)
					return;
				const int chosen = opBox->currentData().toInt();
				if (chosen == CheckerPalette && checkerMask)
				{
					Status("Only one UV checker is supported per graph.");
					return;
				}
				if ((chosen == CheckerPalette && gradientNode) ||
					((chosen == int(Op::Gradient) || chosen == StripePalette) && (checkerMask || gradientNode)))
				{
					Status("Only one spatial node is supported per graph.");
					return;
				}
				if (draft.nodes.size() >= MaxNodes)
				{
					Status("Graph node limit reached.");
					return;
				}
				Node node;
				node.id = 1;
				while (Find(node.id))
					++node.id;
				node.op = chosen == CheckerPalette ? Op::Scalar : chosen == StripePalette ? Op::Gradient : static_cast<Op>(chosen);
				if (chosen == CheckerPalette)
				{
					checkerMask = node.id;
					checkerCells = 3;
				}
				else if (node.op == Op::Gradient)
				{
					gradientNode = node.id;
					gradientAxis = GradientAxis::U;
					gradientPattern = chosen == StripePalette ? GradientPattern::Stripes : GradientPattern::Ramp;
					gradientSteps = chosen == StripePalette ? 4 : MaxGradientSteps;
				}
				else if (node.op == Op::Scalar)
					node.constant[0] = .5;
				else if (node.op == Op::Color)
					node.constant = {1, 1, 1};
				draft.nodes.push_back(node);
				QPointF position = view->mapToScene(view->viewport()->rect().center()) + QPointF(20, 20);
				for (std::size_t attempt = 0; attempt <= MaxNodes; ++attempt)
				{
					const QRectF proposed(position, QSizeF(Width + 20, 140));
					bool overlap = false;
					for (auto* card : cards)
						overlap = overlap || proposed.intersects(card->sceneBoundingRect().adjusted(-10, -10, 10, 10));
					if (!overlap)
						break;
					position += QPointF(Width + 40, 0);
				}
				positions[node.id] = position;
				dirty = true;
				clearRequested = false;
				Rebuild();
				cards[node.id]->setSelected(true);
				view->ensureVisible(cards[node.id]);
				Validation();
			}
			void DuplicateSelected()
			{
				if (unavailable)
					return;
				std::vector<NodeId> selected;
				QRectF bounds;
				for (auto* item : scene->selectedItems())
				{
					const NodeId id = item->data(0).toUInt();
					if (id && item->data(1).toString() == "node")
					{
						selected.push_back(id);
						bounds = bounds.united(item->sceneBoundingRect());
					}
				}
				if (selected.empty())
				{
					Status("Select nodes to duplicate.");
					return;
				}
				Compiled validated;
				QString error;
				if (!CompileDocumentGraph(draft, checkerMask, checkerCells, validated, error, gradientNode, gradientAxis, gradientSteps, gradientPattern))
				{
					Status("Duplicate: " + error);
					return;
				}
				const auto result = DuplicateNodes(draft, std::move(selected), checkerMask ? checkerMask : gradientNode);
				if (!result)
				{
					Status(QString::fromLatin1(DuplicateMessage(result.error)));
					return;
				}
				const QPointF offset(scene->itemsBoundingRect().right() - bounds.left() + 40, 0);
				for (const auto& mapping : result.ids)
					positions[mapping.second] = cards.value(mapping.first)->pos() + offset;
				pending = 0;
				dirty = true;
				clearRequested = false;
				Rebuild();
				for (const auto& mapping : result.ids)
					cards.value(mapping.second)->setSelected(true);
				view->ensureVisible(cards.value(result.ids.front().second));
				Validation();
			}
			void RemoveSelected()
			{
				if (unavailable)
					return;
				QSet<NodeId> removed;
				for (auto* item : scene->selectedItems())
				{
					const NodeId id = item->data(0).toUInt();
					if (id && item->data(1).toString() == "node")
						removed.insert(id);
				}
				if (removed.isEmpty())
					return;
				if (removed.contains(checkerMask))
					checkerMask = checkerCells = 0;
				if (removed.contains(gradientNode))
				{
					gradientNode = gradientSteps = 0;
					gradientAxis = GradientAxis::U;
				}
				draft.nodes.erase(std::remove_if(draft.nodes.begin(), draft.nodes.end(),
					[&](const Node& node) { return removed.contains(node.id); }), draft.nodes.end());
				for (Node& node : draft.nodes)
					for (NodeId& input : node.inputs)
						if (removed.contains(input))
							input = 0;
				for (NodeId& output : draft.outputs)
					if (removed.contains(output))
						output = 0;
				pending = 0;
				dirty = true;
				clearRequested = false;
				Rebuild();
				for (NodeId id : removed)
					positions.remove(id);
				Validation();
			}
			void Inspector()
			{
				const Node* node = Selected();
				inspected = node ? node->id : 0;
				selectedLabel->setText(node ? QString("Node %1: %2").arg(node->id).arg(NodeName(*node)) : "No node selected");
				const bool checker = node && node->id == checkerMask;
				const bool gradient = node && node->id == gradientNode;
				const bool color = node && node->op == Op::Color;
				const bool scalar = node && node->op == Op::Scalar && !checker;
				checkerCellsLabel->setVisible(checker);
				checkerCellsBox->setVisible(checker);
				if (checker)
				{
					const QSignalBlocker block(checkerCellsBox);
					checkerCellsBox->setValue(int(checkerCells));
				}
				gradientAxisLabel->setVisible(gradient);
				gradientAxisBox->setVisible(gradient);
				gradientStepsLabel->setVisible(gradient);
				gradientStepsBox->setVisible(gradient);
				if (gradient)
				{
					const QSignalBlocker axisBlock(gradientAxisBox), stepsBlock(gradientStepsBox);
					gradientAxisBox->setCurrentIndex(gradientAxisBox->findData(int(gradientAxis)));
					const bool stripes = gradientPattern == GradientPattern::Stripes;
					gradientStepsLabel->setText(stripes ? "Repeats" : "Steps");
					gradientStepsBox->setRange(stripes ? 1 : 2, stripes ? int(MaxStripeCells) : int(MaxGradientSteps));
					gradientStepsBox->setValue(int(gradientSteps));
				}
				for (int i = 0; i < 3; ++i)
				{
					const bool show = color || (scalar && i == 0);
					fields[i]->setVisible(show);
					fieldLabels[i]->setVisible(show);
					if (show)
					{
						fieldLabels[i]->setText(color ? QString("RGB").mid(i, 1) : "Value");
						fields[i]->setText(QString::number(node->constant[i], 'g', 17));
					}
				}
				colorButton->setVisible(color);
			}
			void EditConstant(int index, bool final)
			{
				Node* node = Find(inspected);
				if (unavailable || !node || node->id == checkerMask ||
					(node->op != Op::Color && (node->op != Op::Scalar || index != 0)))
					return;
				bool ok = false;
				const double value = fields[index]->text().toDouble(&ok);
				if (!ok || !Numeric(value))
				{
					if (final)
						fields[index]->setText(QString::number(node->constant[index], 'g', 17));
					Status("Enter a finite numeric value.");
					return;
				}
				if (node->constant[index] != value)
				{
					node->constant[index] = value;
					RefreshConstant(*node);
					dirty = true;
					clearRequested = false;
					Validation();
				}
			}
			void ChooseColor()
			{
				Node* node = Selected();
				if (!node || node->op != Op::Color)
					return;
				const NodeId id = node->id;
				const QColor initial = QColor::fromRgbF(std::clamp(node->constant[0], 0.0, 1.0),
					std::clamp(node->constant[1], 0.0, 1.0), std::clamp(node->constant[2], 0.0, 1.0));
				auto* dialog = new QColorDialog(initial, this);
				dialog->setAttribute(Qt::WA_DeleteOnClose);
				connect(dialog, &QColorDialog::colorSelected, this, [this, id](const QColor& chosen) {
					auto* current = Find(id);
					if (!current || !chosen.isValid())
						return;
					current->constant = {chosen.redF(), chosen.greenF(), chosen.blueF()};
					RefreshConstant(*current);
					dirty = true;
					clearRequested = false;
					Inspector();
					Validation();
				});
				dialog->setModal(false);
				dialog->show();
			}
			void ApplyDraft()
			{
				if (unavailable || !dirty)
					return;
				auto* timeline = Target();
				if (!timeline)
				{
					Status("The target shape no longer exists.");
					return;
				}
				if (!global::_app->window_state.QStr().isEmpty() || global::_app->window_place)
				{
					Status("Finish the active editor operation before applying.");
					return;
				}
				if (CurrentText(timeline) != base)
				{
					Status("Material changed elsewhere. Reload before applying.");
					return;
				}
				std::shared_ptr<const Document> document;
				if (!clearRequested)
				{
					QString error;
					document = DraftDocument(error);
					if (!document)
					{
						Status("Draft: " + error);
						return;
					}
				}
				if (!SetDocument(timeline, std::move(document)))
				{
					Status("Unable to apply graph.");
					return;
				}
				base = CurrentText(timeline);
				dirty = false;
				clearRequested = false;
				Status("Applied.");
			}

			IntType targetId;
			QString targetSaveId, base;
			Graph draft;
			bool dirty = false, clearRequested = false, rebuilding = false, forced = false, unavailable = false;
			NodeId pending = 0, inspected = 0, checkerMask = 0, checkerCells = 0, gradientNode = 0, gradientSteps = 0;
			GradientAxis gradientAxis = GradientAxis::U;
			GradientPattern gradientPattern = GradientPattern::Ramp;
			QGraphicsScene* scene = nullptr;
			Canvas* view = nullptr;
			QComboBox* opBox = nullptr;
			QLabel* selectedLabel = nullptr;
			QLabel* status = nullptr;
			QPushButton* colorButton = nullptr;
			QPushButton* loadButton = nullptr;
			QPushButton* saveButton = nullptr;
			QPushButton* addButton = nullptr;
			QPushButton* removeButton = nullptr;
			QPushButton* duplicateButton = nullptr;
			QPushButton* clearButton = nullptr;
			QPushButton* applyButton = nullptr;
			QSpinBox* checkerCellsBox = nullptr;
			QLabel* checkerCellsLabel = nullptr;
			QLabel* gradientAxisLabel = nullptr;
			QLabel* gradientStepsLabel = nullptr;
			QComboBox* gradientAxisBox = nullptr;
			QSpinBox* gradientStepsBox = nullptr;
			std::array<QLineEdit*, 3> fields{};
			std::array<QLabel*, 3> fieldLabels{};
			QHash<NodeId, QPointF> positions;
			QHash<NodeId, NodeCard*> cards;
			QHash<NodeId, Ports> ports;
			QHash<NodeId, QGraphicsSimpleTextItem*> constantLabels;
			QVector<QGraphicsPathItem*> wires;
		};

		QPointer<Editor> editor;
		quint64 editorGeneration = 0;
	}

	QDialog* OpenEditor(obj_timeline* timeline)
	{
		if (!Supports(timeline) || !App || !App->mainWindow)
			return nullptr;
		if (editor)
		{
			if (editor->TargetId() == timeline->id)
			{
				editor->show();
				editor->raise();
				editor->activateWindow();
				return editor;
			}
			if (!editor->close())
				return nullptr;
		}
		editor = new Editor(timeline, App->mainWindow);
		editor->show();
		editor->raise();
		return editor;
	}

	void RequestEditor(obj_timeline* timeline)
	{
		if (!Supports(timeline) || !App || !App->mainWindow)
			return;
		const IntType id = timeline->id;
		const QString saveId = timeline->save_id.ToStr().QStr();
		const quint64 generation = editorGeneration;
		QTimer::singleShot(0, App->mainWindow, [id, saveId, generation] {
			auto* current = ObjTypeOpt(obj_timeline, id);
			if (generation == editorGeneration && current && current->save_id.ToStr().QStr() == saveId)
				OpenEditor(current);
		});
	}

	void CloseEditor()
	{
		++editorGeneration;
		if (editor)
		{
			editor->ForceClose();
			editor.clear();
		}
	}
}
