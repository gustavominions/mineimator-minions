#include "World/World.hpp"
#include "World/SceneryAttachmentOwnership.hpp"
#include "World/Schematic.hpp"
#include "World/SchematicPaletteIndex.hpp"
#include <cstring>
#include <algorithm>
#include <functional>
#include <limits>
#include "Animation/ChannelCurves.hpp"
#include "Animation/ChannelCurveEditor.hpp"
#include "Animation/AnimationLayerDialog.hpp"
#include "Animation/AnimationLayerService.hpp"
#include "Animation/PoseLibraryDialog.hpp"
#include "Animation/PoseLibraryService.hpp"
#include "Animation/PosePartIndex.hpp"
#include "Animation/NativeTimelineEdit.hpp"
#include <QListWidget>
#include "Animation/AnimationLayerMixer.hpp"
#include "Animation/AnimationLayerDocument.hpp"
#include <QListWidget>
#include <QLabel>
#include <QPointer>
#include "Asset/Object.hpp"
#include "Asset/DataStructure.hpp"
#include "Asset/Sound.hpp"
#include "Asset/VertexBuffer.hpp"
#include "Asset/Sprite.hpp"
#include "Render/GraphicsApiHandler.hpp"
#include <cmath>
#include <array>
#include "Compress.hpp"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include "AppHandler.hpp"
#include "Mcp/McpServer.hpp"
#include <QApplication>
#include <QDialog>
#include <QMessageBox>
#include <QTimer>
#include <QThread>
#include <QComboBox>
#include <QLineEdit>
#include <QKeyEvent>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QPushButton>
#include <QCheckBox>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include "ExportJob.hpp"
#include <QTableWidget>
#include <QTemporaryDir>
#include <QFile>
#include <QDataStream>
#include <memory>
#include <cstdio>
#include <exception>
#include "native_preview_mesh_benchmark.hpp"

namespace CppProject
{
	static void AtlasWord(QCryptographicHash& hash, uint32_t value)
	{
		const char bytes[4] = {char(value >> 24), char(value >> 16), char(value >> 8), char(value)};
		hash.addData(bytes, 4);
	}

	static void AtlasName(QCryptographicHash& hash, const QString& name)
	{
		const QByteArray bytes = name.toUtf8();
		AtlasWord(hash, uint32_t(bytes.size()));
		hash.addData(bytes);
	}

	static uint32_t AtlasPixel(uint32_t slot)
	{
		if (slot >= uint32_t(BlockStyle::previewColors.size()) ||
			slot >= PREVIEW_TEXTURE_SIZE * PREVIEW_TEXTURE_SIZE)
			throw QString("preview atlas slot outside populated colors: %1").arg(slot);
		return BlockStyle::previewImage.pixelColor(slot % PREVIEW_TEXTURE_SIZE, slot / PREVIEW_TEXTURE_SIZE).rgba();
	}

	static QByteArray PreviewAtlasSemanticDigest()
	{
		const bool details = qEnvironmentVariableIntValue("MINEIMATOR_WORLD_ATLAS_DETAILS") == 1;
		QMap<QString, uint16_t> biomes, blocks;
		for (auto it = Preview::mcBiomeIdIndexMap.constBegin(); it != Preview::mcBiomeIdIndexMap.constEnd(); ++it)
			biomes.insert(it.key().QStr(), it.value());
		for (auto it = Preview::mcBlockIdStyleIndexMap.constBegin(); it != Preview::mcBlockIdStyleIndexMap.constEnd(); ++it)
			blocks.insert(it.key().QStr(), it.value());
		if (biomes.isEmpty() || blocks.isEmpty())
			throw QString("missing preview atlas biome or block mapping");

		QCryptographicHash hash(QCryptographicHash::Sha256);
		AtlasWord(hash, uint32_t(Preview::biomeTints.size()));
		AtlasWord(hash, uint32_t(biomes.size()));
		for (auto it = biomes.constBegin(); it != biomes.constEnd(); ++it)
		{
			uint16_t index = it.value();
			if (index >= Preview::biomeTints.size())
				throw QString("preview biome index outside tint map");
			const BiomeTint& tint = Preview::biomeTints[index];
			AtlasName(hash, it.key());
			AtlasWord(hash, uint32_t(tint.grass));
			AtlasWord(hash, uint32_t(tint.foliage));
			AtlasWord(hash, uint32_t(tint.water));
			if (details)
				std::fprintf(stderr, "WORLD_ATLAS_BIOME %s %08x %08x %08x\n", qPrintable(it.key()),
					uint32_t(tint.grass), uint32_t(tint.foliage), uint32_t(tint.water));
		}
		AtlasWord(hash, uint32_t(blocks.size()));
		for (auto it = blocks.constBegin(); it != blocks.constEnd(); ++it)
		{
			uint16_t index = it.value();
			if (index >= BlockStyle::blockStyles.Size() || index >= BlockStyle::blockPreviewStates.Size())
				throw QString("preview block index outside style map");
			const BlockStyle* style = BlockStyle::blockStyles.Value(index);
			if (!style)
				throw QString("missing preview block style");
			QCryptographicHash block(QCryptographicHash::Sha256);
			AtlasName(block, it.key());
			const uint32_t flags = BlockStyle::blockPreviewStates.Value(index).value;
			const uint32_t waterlogged = World::mcBlockIdWaterloggedMap.value(StringType(it.key()), false) ? 1u : 0u;
			const uint32_t top = AtlasPixel(style->topPos), side = AtlasPixel(style->sidePos);
			AtlasWord(block, flags);
			AtlasWord(block, uint32_t(style->tint));
			AtlasWord(block, waterlogged);
			AtlasWord(block, top);
			AtlasWord(block, side);
			if (style->tint != BlockStyle::NONE)
				for (auto biome = biomes.constBegin(); biome != biomes.constEnd(); ++biome)
				{
					const uint32_t tintedTop = AtlasPixel(uint32_t(style->topPos) + biome.value());
					const uint32_t tintedSide = AtlasPixel(uint32_t(style->sidePos) + biome.value());
					AtlasName(block, biome.key());
					AtlasWord(block, tintedTop);
					AtlasWord(block, tintedSide);
					if (details)
						std::fprintf(stderr, "WORLD_ATLAS_TINT %s %s %08x %08x\n", qPrintable(it.key()),
							qPrintable(biome.key()), tintedTop, tintedSide);
				}
			const QByteArray digest = block.result();
			hash.addData(digest);
			if (details)
				std::fprintf(stderr, "WORLD_ATLAS_BLOCK %s %u %d %u %08x %08x %s\n", qPrintable(it.key()),
					flags, int(style->tint), waterlogged, top, side, digest.toHex().constData());
		}
		return hash.result().toHex();
	}

	static void CheckPreviewAtlasCache()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_WORLD_ATLAS_TEST") == 1;
		static bool done = false;
		if (!enabled || done || !global::_app || !Region::loader || load_active() ||
			global::_app->window_state != "" || global::mc_res == null_ || !World::preview || !BlockStyle::airStyle)
			return;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return;
		done = true;
		try
		{
			QCryptographicHash hash(QCryptographicHash::Sha256);
			for (int y = 0; y < PREVIEW_TEXTURE_SIZE; y++)
				for (int x = 0; x < PREVIEW_TEXTURE_SIZE; x++)
					AtlasWord(hash, BlockStyle::previewImage.pixelColor(x, y).rgba());
			const QByteArray semantics = PreviewAtlasSemanticDigest();
			std::fprintf(stderr, "WORLD_ATLAS_CACHE %d %d %s %s\n", int(mcRes->pack_cache_loaded),
				int(BlockStyle::previewColors.size()), hash.result().toHex().constData(), semantics.constData());
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "world preview atlas check failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
	}

	static void CheckPreviewVertexReuse()
	{
		Region region("r.0.0.mca","overworld");
		QByteArray data = QByteArray::fromHex(
			"0a0000"
			"03000b4461746156657273696f6e00000e74"
			"03000478506f7300000001"
			"0300047a506f7300000001"
			"00");
		Chunk chunk(&region, data, WorldBox(), 33);
		if (chunk.error || chunk.regionPos.x != SECTION_SIZE || chunk.regionPos.z != SECTION_SIZE ||
			chunk.regionPos.y != CHUNK_HEIGHT_MIN)
			throw QString("synthetic preview chunk initialization failed");
		chunk.faceDataSizeX = 1;
		chunk.faceDataSizeXZ = 1;
		chunk.faceDataSizeTotal = SECTION_SIZE;
		chunk.vertexDataSizeX = 2;
		chunk.vertexDataSizeXZ = 4;
		chunk.vertexDataSizeTotal = SECTION_SIZE * 4;
		const WorldVec begin(0, 0, 0), end(1, SECTION_SIZE, 1);
		const uint32_t low = 17, high = (1024u << 6) | low;
		const WorldVec corners[2][4] = {
			{{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}},
			{{1, 0, 1}, {1, 0, 0}, {1, 1, 0}, {1, 1, 1}}
		};
		const unsigned triangles[] = {0, 1, 2, 2, 3, 0};
		auto check = [&](uint32_t top, uint32_t right, IntType expectedVertices)
		{
			Chunk::Mesh probe;
			Chunk::FaceData faces[SECTION_SIZE] = {};
			Chunk::VertexData vertices[SECTION_SIZE * 4] = {};
			probe.faceData[0] = faces;
			probe.vertexData[0] = vertices;
			faces[0].blockData[Chunk::TOP] = top;
			faces[0].blockData[Chunk::RIGHT] = right;
			probe.vertices.heap.Alloc(4, false);
			probe.indices.heap.Alloc(6, false);
			const WorldVertex* vertexStorage = probe.vertices.heap.Data();
			const uint32_t* indexStorage = probe.indices.heap.Data();
			chunk.GenerateFaceTriangles(probe, Chunk::TOP, faces[0], 0, 0, 0, begin, end);
			if (probe.vertices.heap.Data() != vertexStorage || probe.indices.heap.Data() != indexStorage ||
				probe.vertices.heap.Size() != 4 || probe.indices.heap.Size() != 6 ||
				probe.vertices.Size() != 4 || probe.indices.Size() != 6)
				throw QString("preview reserved quad storage changed");
			chunk.GenerateFaceTriangles(probe, Chunk::RIGHT, faces[0], 0, 0, 0, begin, end);
			if (probe.indices.Size() != 12)
				throw QString("preview packed key changed triangle count");
			for (unsigned face = 0; face < 2; face++)
				for (unsigned j = 0; j < 6; j++)
				{
					const uint32_t index = probe.indices.Value(face * 6 + j);
					if (index >= uint32_t(probe.vertices.Size()))
						throw QString("preview packed key index out of range");
					const WorldVertex& vertex = probe.vertices.Value(index);
					const WorldVec corner = corners[face][triangles[j]];
					const uint32_t expectedPos = (uint32_t(SECTION_SIZE + corner.x) << 20) |
						(uint32_t(corner.y) << 10) | uint32_t(SECTION_SIZE + corner.z);
					const uint32_t expectedData = face ? right : top;
					if (vertex.pos != expectedPos || vertex.data != expectedData)
						throw QString("preview packed key face %1 corner %2 expected pos/data %3/%4 got %5/%6")
							.arg(face).arg(j).arg(expectedPos).arg(expectedData).arg(vertex.pos).arg(vertex.data);
				}
			if (probe.vertices.Size() != expectedVertices)
				throw QString("preview packed key expected %1 vertices, got %2")
					.arg(qint64(expectedVertices)).arg(qint64(probe.vertices.Size()));
		};
		check(high, low, 8);
		check(high, high, 6);
		check(low, low, 6);
		std::fprintf(stderr, "preview packed vertex keys and expanded triangles verified\n");
	}

	static void CheckUniformPreviewFaces()
	{
		auto makeRegion=[](const QString& name) {
			auto region=std::make_unique<Region>(name,"overworld");
			std::memset(region->loadedSections,0,sizeof(region->loadedSections));
			std::memset(region->chunkStatus,0,sizeof(region->chunkStatus));
			region->loadStatus=Region::LOADED;
			return region;
		};
		auto center=makeRegion("r.0.0.mca"),right=makeRegion("r.1.0.mca"),left=makeRegion("r.-1.0.mca"),
			front=makeRegion("r.0.1.mca"),back=makeRegion("r.0.-1.mca");
		center->adjacent[Region::RIGHT]=right.get(); right->adjacent[Region::LEFT]=center.get();
		center->adjacent[Region::LEFT]=left.get(); left->adjacent[Region::RIGHT]=center.get();
		center->adjacent[Region::FRONT]=front.get(); front->adjacent[Region::BACK]=center.get();
		center->adjacent[Region::BACK]=back.get(); back->adjacent[Region::FRONT]=center.get();
		auto add=[](Region& region,int x,int z) {
			QByteArray bytes;
			QDataStream out(&bytes,QIODevice::WriteOnly);
			out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& v) {out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
			auto tag=[&](quint8 type,const QByteArray& key){out<<type;name(key);};
			auto integer=[&](const QByteArray& key,int v){tag(3,key);out<<qint32(v);};
			auto str=[&](const QByteArray& key,const QByteArray& v){tag(8,key);name(v);};
			auto array=[&](const QByteArray& key,const QByteArray& v){tag(7,key);out<<qint32(v.size());out.writeRawData(v.constData(),v.size());};
			tag(10,"");integer("DataVersion",5009);integer("xPos",int(region.x)*REGION_SIZE_CHUNKS+x);
			integer("zPos",int(region.z)*REGION_SIZE_CHUNKS+z);str("Status","minecraft:full");
			const QByteArray ids[]={"minecraft:bedrock","minecraft:glass","minecraft:oak_leaves","minecraft:stone","minecraft:water","minecraft:uniform_fixture_unknown"};
			tag(9,"sections");out<<quint8(10)<<qint32(6);
			for(int y=0;y<6;++y)
			{
				tag(1,"Y");out<<qint8(y);
				tag(10,"block_states");tag(9,"palette");
				if(y<5){out<<quint8(8)<<qint32(1);name(ids[y]);}
				else
				{
					out<<quint8(10)<<qint32(1);str("id",ids[y]);tag(10,"properties");
					str("waterlogged","true");out<<quint8(0)<<quint8(0);
				}
				out<<quint8(0);
				tag(10,"biomes");tag(9,"palette");out<<quint8(8)<<qint32(1);name("minecraft:forest");out<<quint8(0);
				QByteArray sky(2048,char(0)),block(2048,char(0));
				for(int k=0;k<2048;++k)
				{
					sky[k]=char((k*37+y*19+x*7+z*3)&255);
					block[k]=char((k*23+y*13+x*5+z*11)&255);
				}
				array("SkyLight",sky);array("BlockLight",block);out<<quint8(0);
			}
			tag(9,"block_entities");out<<quint8(10)<<qint32(0)<<quint8(0);
			if(out.status()!=QDataStream::Ok)throw QString("uniform preview fixture encoding failed");
			const int slot=z*REGION_SIZE_CHUNKS+x;
			if(region.chunks[slot])throw QString("duplicate uniform preview fixture chunk");
			auto* chunk=new Chunk(&region,bytes,WorldBox(),slot);
			region.chunks[slot]=chunk;
			if(chunk->error)throw QString("uniform preview fixture parsing failed");
			return chunk;
		};
		QVector<Chunk*> chunks;
		const int positions[][2]={{0,0},{31,0},{31,31},{0,31},{0,16},{31,16},{16,0},{16,31}};
		for(const auto& p:positions)
		{
			chunks.append(add(*center,p[0],p[1]));
			if(!p[0])add(*left,31,p[1]);
			if(p[0]==31)add(*right,0,p[1]);
			if(!p[1])add(*back,p[0],31);
			if(p[1]==31)add(*front,p[0],0);
		}
		QVector<Section*> uniform;
		QVector<uint16_t> styleIndices;
		for(auto* chunk:chunks)
		for(IntType slot=0;slot<CHUNK_SECTIONS;++slot)
		{
			auto* section=chunk->sections[slot];
			if(!section)throw QString("uniform preview fixture section missing");
			const int y=int(slot)+CHUNK_SECTION_MIN;
			const auto& p=section->preview;
			if(y<0||y>=6)
			{
				if(p.hasBlocks||p.blockStyleIndices.Size()||p.states.Size())
					throw QString("uniform preview fixture unexpected nonempty placeholder");
				continue;
			}
			const char* ids[]={"bedrock","glass","oak_leaves","stone","water","uniform_fixture_unknown"};
			const uint16_t style=Preview::filteredMcBlockIdStyleIndexMap.value(StringType(ids[y]));
			const bool wet=y==5;
			if((y!=1&&!wet&&!style)||(wet&&style)||style>=BlockStyle::blockStyles.Size())
				throw QString("uniform preview fixture missing expected mapped material at y=%1").arg(y);
			if(p.hasBlocks!=(style!=0||wet)||p.singleBlockStyle!=BlockStyle::blockStyles.Value(style)||
				p.singleState.IsBlock()!=(style!=0)||p.singleState.IsWaterlogged()!=wet||
				p.blockStyleIndices.Size()||p.states.Size()!=SECTION_SIZE3)
				throw QString("uniform preview fixture y=%1 lost resolved singleton or varying light: style=%2 blocks=%3 styles=%4 states=%5")
					.arg(y).arg(style).arg(int(p.hasBlocks)).arg(qint64(p.blockStyleIndices.Size())).arg(qint64(p.states.Size()));
			if(y==1&&uniform.size()==1)
				std::fprintf(stderr,"uniform preview glass resolved style=%u blocks=%d light states=%lld\n",
					unsigned(style),int(p.hasBlocks),static_cast<long long>(p.states.Size()));
			uniform.append(section);styleIndices.append(style);
		}
		if(uniform.size()!=48)throw QString("uniform preview fixture coverage incomplete");
		bool hidden=false,wetAir=false,solid=false,transparent=false;
		for(auto* section:uniform)
		{
			const auto& p=section->preview;
			hidden|=p.hideBedrock&&p.singleBlockStyle==BlockStyle::bedrockStyle;
			wetAir|=!p.singleState.IsBlock()&&p.singleState.IsWaterlogged();
			solid|=p.singleState.IsBlock()&&p.singleState.IsSolid();
			transparent|=p.singleState.IsBlock()&&!p.singleState.IsSolid();
		}
		if(!hidden||!wetAir||!solid||!transparent)throw QString("uniform preview fixture material flags missing");
		auto snapshot=[&](Region::GenerateMode mode) {
			QVector<QByteArray> output;
			qint64 indices=0;
			for(auto* chunk:chunks)
			{
				for(auto& mesh:chunk->meshes){mesh.vertices.Reset();mesh.indices.Reset();}
				chunk->GeneratePreview(mode);
				for(const auto& mesh:chunk->meshes)
				{
					for(IntType i=0;i<mesh.indices.Size();++i)
						if(mesh.indices.Value(i)>=uint32_t(mesh.vertices.Size()))throw QString("uniform preview invalid index");
					indices+=mesh.indices.Size();
					output.append(QByteArray(reinterpret_cast<const char*>(mesh.vertices.Data()),int(mesh.vertices.SizeInBytes())));
					output.append(QByteArray(reinterpret_cast<const char*>(mesh.indices.Data()),int(mesh.indices.SizeInBytes())));
				}
			}
			if(!indices)throw QString("uniform preview fixture empty");
			return output;
		};
		for(int mode=0;mode<Region::GenerateModeAmount;++mode)
		{
			const auto expected=snapshot(Region::GenerateMode(mode));
			for(int i=0;i<uniform.size();++i)
			{
				auto& p=uniform[i]->preview;
				p.blockStyleIndices.Alloc(SECTION_SIZE3,false);
				std::fill_n(p.blockStyleIndices.data,SECTION_SIZE3,styleIndices[i]);
			}
			const auto expanded=snapshot(Region::GenerateMode(mode));
			for(auto* section:uniform)section->preview.blockStyleIndices.FreeData();
			if(expected!=expanded)throw QString("singleton and expanded uniform preview geometry differ");
		}
		std::fprintf(stderr,"uniform preview singleton and expanded geometry verified across all boundaries\n");
	}

	static void CheckPlayerOrder(const QString& root)
	{
		SaveInfo info;
		if (!World::ReadSave(QDir(root).filePath("player-order"), info) || !info.hasPlayer ||
			info.playerDim != "overworld" || info.playerPos.x != 25 || info.playerPos.y != 71.5 ||
			info.playerPos.z != 5 || info.playerRot.x != 10 || info.playerRot.y != 150)
			throw QString("multiplayer preview did not choose newest player");
		if (!World::ReadSave(QDir(root).filePath("player-order"), info, false) || info.hasPlayer)
			throw QString("player metadata loaded without request");
		if (!World::ReadSave(QDir(root).filePath("player-embedded"), info) || !info.hasPlayer ||
			info.playerDim != "the_nether" || info.playerPos.x != 3 || info.playerPos.y != 65.5 ||
			info.playerPos.z != 5 || info.playerRot.x != -5 || info.playerRot.y != 90)
			throw QString("embedded local player did not retain precedence");
		std::fprintf(stderr, "newest multiplayer record and embedded player precedence verified\n");
	}

	static void CheckNativeKeyframeMove(ScopeAny appScope)
	{
		const IntType a = new_tl(e_tl_type_CAMERA);
		const IntType b = new_tl(e_tl_type_CAMERA);
		obj_timeline* ta = ObjTypeOpt(obj_timeline, a);
		obj_timeline* tb = ObjTypeOpt(obj_timeline, b);
		if (!ta || !tb || ds_list_size(ta->keyframe_list) || ds_list_size(tb->keyframe_list))
			throw QString("native keyframe fixture creation failed");

		const QVector<IntType> originalA{0, 4, 8, 12};
		const QVector<IntType> originalB{0, 3, 6, 9};
		auto create = [&](IntType timeline, const QVector<IntType>& positions, IntType offset)
		{
			QVector<IntType> ids;
			for (IntType i = 0; i < positions.size(); i++)
			{
				const IntType id = tl_keyframe_add(ScopeAny(timeline), positions[i]);
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
				if (!key || key->position.ToReal() != positions[i])
					throw QString("native keyframe fixture insertion failed");
				key->value[e_value_POS_X] = offset + i * 10;
				ids.append(id);
			}
			return ids;
		};
		const QVector<IntType> af = create(a, originalA, 20);
		const QVector<IntType> bf = create(b, originalB, 100);
		const QVector<IntType> originalOrder{0, 1, 2, 3};

		tl_update_list(appScope);
		tl_update_values(ScopeAny(a));
		tl_update_values(ScopeAny(b));
		tl_update_matrix(appScope);
		app_update_tl_edit(appScope);
		project_update_counts();

		auto check = [&](IntType timeline, const QVector<IntType>& ids, const QVector<IntType>& order,
			const QVector<IntType>& positions, IntType offset, const char* phase, bool isA)
		{
			obj_timeline* target = ObjTypeOpt(obj_timeline, timeline);
			List* list = target ? FindList(target->keyframe_list) : nullptr;
			QString error;
			if (!list || list->vec.size() != order.size())
				error = QString("%1: %2 expected %3 keyframes, got %4").arg(phase)
					.arg(isA ? "target" : "unrelated").arg(order.size()).arg(list ? list->vec.size() : -1);
			else
				for (int i = 0; i < order.size(); i++)
				{
					IntType id = list->vec[i].value.ToInt();
					obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
					if (id != ids[order[i]] || !key || key->position.ToReal() != positions[i] ||
						key->value.Value(e_value_POS_X).ToReal() != offset + order[i] * 10)
					{
						error = QString("%1: %2 frame %3 expected id %4 at %5, got id %6")
							.arg(phase).arg(isA ? "target" : "unrelated").arg(i)
							.arg(qint64(ids[order[i]])).arg(qint64(positions[i])).arg(qint64(id));
						break;
					}
				}
			if (!error.isEmpty())
			{
				if (list)
					for (int i = 0; i < order.size(); i++)
					{
						const IntType id = ids[order[i]];
						if (ds_list_find_index(target->keyframe_list, id) < 0 && ObjTypeOpt(obj_keyframe, id))
							tl_keyframe_add(ScopeAny(timeline), positions[i], id);
					}
				throw error;
			}
		};

		auto verify = [&](const QVector<IntType>& order, const QVector<IntType>& positions, const char* phase)
		{
			check(a, af, order, positions, 20, phase, true);
			check(b, bf, originalOrder, originalB, 100, phase, false);
		};
		auto selectOther = [&](bool keyframe)
		{
			tl_deselect_all();
			if (keyframe)
				tl_keyframe_select(bf[2]);
			else
				tl_select(ScopeAny(b));
			app_update_tl_edit(appScope);
		};
		auto checkSelection = [&](bool selected, bool keyframe)
		{
			if (ta->selected || bool(tb->selected) != selected)
				throw QString("native keyframe move replay changed timeline selection");
			for (IntType id : af)
				if (ObjTypeOpt(obj_keyframe, id)->selected)
					throw QString("native keyframe move replay selected target keyframe");
			for (IntType id : bf)
				if (bool(ObjTypeOpt(obj_keyframe, id)->selected) != (keyframe && id == bf[2]))
					throw QString("native keyframe move replay changed unrelated keyframe selection");
		};
		auto move = [&](IntType delta, const QVector<IntType>& newOrder, const QVector<IntType>& newPositions)
		{
			tl_deselect_all();
			tl_keyframe_select(af[1]);
			tl_keyframe_select(af[2]);
			app_update_tl_edit(appScope);
			global::_app->timeline_mouse_pos = IntType(4);
			action_tl_keyframes_move_start(appScope, af[1]);
			if (global::_app->timeline_move_kf_stretch)
				throw QString("unexpected native stretch mode");
			global::_app->timeline_mouse_pos = IntType(4) + delta;
			action_tl_keyframes_move(appScope);
			action_tl_keyframes_move_done(appScope);
			verify(newOrder, newPositions, "move");

			selectOther(false);
			action_toolbar_undo(appScope);
			verify(originalOrder, originalA, "undo after selecting unrelated timeline");
			checkSelection(true, false);

			selectOther(true);
			action_toolbar_redo(appScope);
			verify(newOrder, newPositions, "redo after selecting unrelated keyframe");
			checkSelection(true, true);

			tl_deselect_all();
			app_update_tl_edit(appScope);
			action_toolbar_undo(appScope);
			verify(originalOrder, originalA, "undo after deselection");
			checkSelection(false, false);
		};
		verify(originalOrder, originalA, "initial");
		move(2, {0, 1, 2, 3}, {0, 6, 10, 12});
		move(4, {0, 1, 3, 2}, {0, 8, 12, 13});
		tl_deselect_all();
		tl_keyframe_select(af[1]);
		tl_keyframe_select(af[2]);
		app_update_tl_edit(appScope);
		global::_app->timeline_marker = IntType(0);
		global::_app->timeline_mouse_pos = IntType(4);
		action_tl_keyframes_scale_start(appScope);
		global::_app->timeline_mouse_pos = IntType(5);
		action_tl_keyframes_scale(appScope);
		action_tl_keyframes_move_done(appScope);
		verify(originalOrder, {0, 5, 10, 12}, "native scale 1.25");
		selectOther(false);
		action_toolbar_undo(appScope);
		verify(originalOrder, originalA, "native scale undo");
		checkSelection(true, false);
		selectOther(true);
		action_toolbar_redo(appScope);
		verify(originalOrder, {0, 5, 10, 12}, "native scale redo");
		checkSelection(true, true);
		action_toolbar_undo(appScope);
		verify(originalOrder, originalA, "native scale final undo");
		std::fprintf(stderr, "native timeline scale action and history passed\n");
		move(4, {0, 1, 3, 2}, {0, 8, 12, 13});
		std::fprintf(stderr, "native keyframe move replay and collision checks passed\n");
		std::fflush(stderr);
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native no-op move fixture directory failed");
		global::_app->project_folder = StringType(directory.path());
		global::_app->project_name = StringType("noop-keyframe-drag");
		global::_app->project_file = StringType(directory.filePath("noop-keyframe-drag.miproject"));
		if (!project_save(appScope))
			throw QString("native no-op move fixture save failed");
		const RealType savedAmount = global::_app->history_amount;
		const RealType savedPosition = global::_app->history_pos;
		if (!(savedPosition > 0) || global::_app->project_changed)
			throw QString("native no-op move fixture missing clean redo");
		const VarType redoEntry = global::_app->history.Value(savedPosition - 1);
		QFile savedFile(directory.filePath("noop-keyframe-drag.miproject"));
		if (!savedFile.open(QIODevice::ReadOnly))
			throw QString("native no-op move fixture read failed");
		const QByteArray originalFile = savedFile.readAll();
		savedFile.close();
		auto verifyNoop = [&](const char* phase) {
			verify(originalOrder, originalA, phase);
			if (global::_app->history_amount != savedAmount || global::_app->history_pos != savedPosition ||
				global::_app->history.Value(savedPosition - 1) != redoEntry || global::_app->project_changed ||
				global::_app->window_busy != "" || global::_app->timeline_move_kf_stretch)
				throw QString("native no-op keyframe history: %1").arg(phase);
			if (!savedFile.open(QIODevice::ReadOnly))
				throw QString("native no-op move fixture reread failed");
			const QByteArray bytes = savedFile.readAll();
			savedFile.close();
			if (bytes != originalFile)
				throw QString("native no-op keyframe history changed saved bytes");
		};
		auto selectMove = [&]() {
			tl_deselect_all();
			tl_keyframe_select(af[1]);
			tl_keyframe_select(af[2]);
			app_update_tl_edit(appScope);
			global::_app->timeline_mouse_pos = IntType(4);
		};
		selectMove();
		action_tl_keyframes_move_start(appScope, af[1]);
		global::_app->timeline_mouse_pos = IntType(6);
		action_tl_keyframes_move(appScope);
		verify(originalOrder, {0, 6, 10, 12}, "native no-op drag preview away");
		global::_app->timeline_mouse_pos = IntType(4);
		action_tl_keyframes_move(appScope);
		verify(originalOrder, originalA, "native no-op drag preview back");
		std::fprintf(stderr, "native no-op drag returned to exact keys with preexisting redo verified\n");
		std::fflush(stderr);
		action_tl_keyframes_move_done(appScope);
		verifyNoop("returned drag discarded redo or dirtied project");
		selectMove();
		action_tl_keyframes_move_start(appScope, af[1]);
		action_tl_keyframes_move_done(appScope);
		verifyNoop("stationary drag discarded redo or dirtied project");
		selectMove();
		global::_app->timeline_marker = IntType(0);
		action_tl_keyframes_scale_start(appScope);
		global::_app->timeline_mouse_pos = IntType(5);
		action_tl_keyframes_scale(appScope);
		verify(originalOrder, {0, 5, 10, 12}, "native scale preview away");
		global::_app->timeline_mouse_pos = IntType(4);
		action_tl_keyframes_scale(appScope);
		action_tl_keyframes_move_done(appScope);
		verifyNoop("returned scale discarded redo or dirtied project");
		selectOther(true);
		action_toolbar_redo(appScope);
		verify({0, 1, 3, 2}, {0, 8, 12, 13}, "preserved preexisting redo");
		checkSelection(true, true);
		action_toolbar_undo(appScope);
		verify(originalOrder, originalA, "preserved preexisting undo");
		std::fprintf(stderr, "native no-op keyframe move and scale preserve existing redo, clean project and exact keys\n");
		std::fflush(stderr);
	}

	static void CheckNativeKeyframeStartIndex(ScopeAny scope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native keyframe index fixture directory failed");
		auto makeTrack = [&](IntType count, IntType offset) {
			const IntType timeline = new_tl(e_tl_type_CAMERA);
			auto* object = ObjTypeOpt(obj_timeline, timeline);
			if (!object || ds_list_size(object->keyframe_list))
				throw QString("native keyframe index track creation failed");
			object->animated = true;
			QVector<IntType> keys;
			keys.reserve(count);
			for (IntType i = 0; i < count; ++i)
			{
				const IntType id = tl_keyframe_add(ScopeAny(timeline), i * 4);
				auto* key = ObjTypeOpt(obj_keyframe, id);
				if (!key || key->position != i * 4)
					throw QString("native keyframe index insertion failed");
				key->value[e_value_POS_X] = offset + i * 3;
				key->value[e_value_ROT_Z] = (i % 90);
				keys.append(id);
			}
			return qMakePair(timeline, keys);
		};
		auto setup = [&](const QString& filename, const QVector<IntType>& timelines) {
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_name = StringType(filename);
			global::_app->project_file = StringType(directory.filePath(filename + ".miproject"));
			global::_app->timeline_marker = 0;
			tl_update_list(scope);
			for (IntType timeline : timelines)
				tl_update_values(ScopeAny(timeline));
			tl_update_matrix(scope);
			tl_update_length();
			app_update_tl_edit(scope);
			project_update_counts();
		};
		auto read = [&]() {
			QFile file(global::_app->project_file.ToStr().QStr());
			if (!file.open(QIODevice::ReadOnly))
				throw QString("native keyframe index save read failed");
			return file.readAll();
		};
		auto save = [&]() {
			if (!project_save(scope) || global::_app->project_changed)
				throw QString("native keyframe index save failed");
			return read();
		};
		auto select = [&](const QVector<IntType>& keys) {
			tl_deselect_all();
			for (IntType key : keys)
				tl_keyframe_select(key);
			app_update_tl_edit(scope);
		};
		auto firstIndices = [&](const QVector<IntType>& keys) {
			QVector<IntType> result;
			result.reserve(keys.size());
			for (IntType id : keys)
			{
				auto* key = ObjTypeOpt(obj_keyframe, id);
				if (!key)
					throw QString("native keyframe index oracle missing key");
				const IntType index = ds_list_find_index(idInt(key->timeline, keyframe_list), id);
				if (index < 0)
					throw QString("native keyframe index oracle missing list entry");
				result.append(index);
			}
			return result;
		};
		auto checkStart = [&](const QVector<IntType>& keys, const QVector<IntType>& indices) {
			for (int i = 0; i < keys.size(); ++i)
			{
				auto* key = ObjTypeOpt(obj_keyframe, keys[i]);
				if (!key || !key->selected || key->move_pos != key->position || key->move_index != indices[i])
					throw QString("native keyframe start first index or position mismatch");
			}
		};
		auto start = [&](bool scale, const QVector<IntType>& keys) {
			global::_app->timeline_mouse_pos = 4;
			if (scale)
				action_tl_keyframes_scale_start(scope);
			else
				action_tl_keyframes_move_start(scope, keys.first());
		};
		auto checkStationary = [&](const QVector<IntType>& keys) {
			select(keys);
			const auto indices = firstIndices(keys);
			const QByteArray original = save();
			const RealType historyAmount = global::_app->history_amount, historyPos = global::_app->history_pos;
			for (bool scale : {false, true})
			{
				start(scale, keys);
				checkStart(keys, indices);
				action_tl_keyframes_move_done(scope);
				if (global::_app->window_busy != "" || global::_app->project_changed ||
					global::_app->history_amount != historyAmount || global::_app->history_pos != historyPos ||
					save() != original)
					throw QString("native stationary keyframe start changed history, dirty state or bytes");
			}
		};
		const auto dense = makeTrack(256, 20);
		const auto medium = makeTrack(256, 100);
		const auto other = makeTrack(4, 200);
		setup("keyframe-start-index", {dense.first, medium.first, other.first});
		checkStationary(other.second);
		checkStationary({dense.second[1], dense.second.last()});
		QVector<IntType> mixed;
		for (int i = 0; i < 16; ++i)
		{
			mixed.append(dense.second[i * 8]);
			mixed.append(medium.second[i * 8]);
		}
		checkStationary(mixed);

		auto* indexedTimeline = ObjTypeOpt(obj_timeline, medium.first);
		const List* indexedList = indexedTimeline ? FindList(indexedTimeline->keyframe_list) : nullptr;
		if (!indexedList || indexedList->vec.size() != 256)
			throw QString("native indexed keyframe fixture list size mismatch");
		for (int i = 0; i < medium.second.size(); ++i)
		{
			const VarType& value = indexedList->vec[i].value;
			if (!value.IsInt() || value.IsVariantRef() || value.Int() != medium.second[i] ||
				value.Int() < -(IntType(1) << 53) || value.Int() > (IntType(1) << 53))
				throw QString("native indexed keyframe fixture is not index eligible");
		}

		auto snapshot = [&]() {
			QVector<VarType> values;
			for (IntType timeline : {dense.first, medium.first, other.first})
			{
				auto* object = ObjTypeOpt(obj_timeline, timeline);
				const List* list = object ? FindList(object->keyframe_list) : nullptr;
				if (!list)
					throw QString("native keyframe index snapshot missing timeline");
				for (const auto& entry : list->vec)
				{
					auto* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
					if (!key)
						throw QString("native keyframe index snapshot missing key");
					values.append(key->id);
					values.append(key->position);
					values.append(key->value.Value(e_value_POS_X));
					values.append(key->value.Value(e_value_ROT_Z));
				}
			}
			return values;
		};
		auto expectedState = [&](IntType selectedCount, bool scale) {
			QVector<VarType> values;
			auto appendTrack = [&](const QVector<IntType>& ids, IntType offset, IntType moved) {
				QMap<IntType, IntType> positions;
				for (IntType i = 0; i < ids.size(); ++i)
				{
					IntType position = i * 4;
					if (i > 0 && i <= moved)
					{
						position = scale ? i * 5 : position + 4;
						if (position % 4 == 0 && position / 4 > moved)
							++position;
					}
					if (positions.contains(position))
						throw QString("native keyframe fixture expected positions collide");
					positions.insert(position, i);
				}
				for (auto it = positions.cbegin(); it != positions.cend(); ++it)
				{
					const IntType i = it.value();
					values.append(ids[i]);
					values.append(it.key());
					values.append(offset + i * 3);
					values.append(i % 90);
				}
			};
			appendTrack(dense.second, 20, 0);
			appendTrack(medium.second, 100, selectedCount);
			appendTrack(other.second, 200, 0);
			return values;
		};
		auto requireSnapshot = [&](const QVector<VarType>& expected, const char* phase) {
			const auto actual = snapshot();
			if (actual != expected)
			{
				int i = 0;
				while (i < actual.size() && i < expected.size() && actual[i] == expected[i]) ++i;
				throw QString("native keyframe mutation state differs: %1, first index %2").arg(phase).arg(i);
			}
		};
		auto requireBytes = [&](const QByteArray& actual, const QByteArray& expected, const char* phase) {
			if (actual != expected)
			{
				int i = 0;
				while (i < actual.size() && i < expected.size() && actual[i] == expected[i]) ++i;
				throw QString("native keyframe mutation bytes differ: %1, first offset %2").arg(phase).arg(i);
			}
		};
		auto requireMarker = [&](RealType expected, const char* phase) {
			if (global::_app->timeline_marker.ToReal() != expected)
				throw QString("native keyframe mutation live marker differs: %1").arg(phase);
		};
		auto requireSavedMarker = [&](const QByteArray& bytes, RealType expected, const char* phase) {
			const auto marker = QJsonDocument::fromJson(bytes).object().value("project").toObject()
				.value("timeline").toObject().value("marker");
			if (!marker.isDouble() || marker.toDouble() != expected)
				throw QString("native keyframe mutation saved marker differs: %1").arg(phase);
		};
		const auto originalState = expectedState(0, false);
		requireSnapshot(originalState, "original");
		const VarType originalMarker = global::_app->timeline_marker;
		requireMarker(0, "original");
		const QByteArray originalBytes = save();
		requireSavedMarker(originalBytes, 0, "original");
		QByteArray finalReference;
		for (IntType selectedCount : {IntType(16), IntType(96)})
		{
			QVector<IntType> selected;
			for (IntType i = 1; i <= selectedCount; ++i)
				selected.append(medium.second[i]);
			const auto indices = firstIndices(selected);
			for (bool scale : {false, true})
			{
				select(selected);
				requireMarker(0, "before start");
				start(scale, selected);
				requireMarker(0, "after start");
				checkStart(selected, indices);
				global::_app->timeline_mouse_pos = scale ? selectedCount + IntType(3) : IntType(8);
				if (scale) action_tl_keyframes_scale(scope);
				else action_tl_keyframes_move(scope);
				action_tl_keyframes_move_done(scope);
				const auto changed = expectedState(selectedCount, scale);
				const RealType changedMarker = scale ? 0 : 8;
				requireSnapshot(changed, "changed");
				requireMarker(changedMarker, "changed");
				const QByteArray persisted = save();
				requireSavedMarker(persisted, changedMarker, "changed");
				select({other.second[1]});
				const RealType historyPos = global::_app->history_pos, historyAmount = global::_app->history_amount;
				action_toolbar_undo(scope);
				requireSnapshot(originalState, "undo");
				requireMarker(changedMarker, "undo");
				if (!ObjTypeOpt(obj_keyframe, other.second[1])->selected ||
					global::_app->history_pos != historyPos + 1 || global::_app->history_amount != historyAmount)
					throw QString("native indexed keyframe undo changed unrelated selection or history");
				action_toolbar_redo(scope);
				requireSnapshot(changed, "redo");
				requireMarker(changedMarker, "redo");
				if (!ObjTypeOpt(obj_keyframe, other.second[1])->selected ||
					global::_app->history_pos != historyPos || global::_app->history_amount != historyAmount)
					throw QString("native indexed keyframe redo changed unrelated selection or history");
				requireBytes(save(), persisted, "redo");
				if (scale && selectedCount == 96) finalReference = persisted;
				action_toolbar_undo(scope);
				requireSnapshot(originalState, "final undo");
				requireMarker(changedMarker, "final undo");
				if (!ObjTypeOpt(obj_keyframe, other.second[1])->selected ||
					global::_app->history_pos != historyPos + 1 || global::_app->history_amount != historyAmount)
					throw QString("native indexed keyframe final undo changed unrelated selection or history");
				global::_app->timeline_marker = originalMarker;
				requireMarker(0, "restored marker");
				const QByteArray restored = save();
				requireSavedMarker(restored, 0, "restored marker");
				requireBytes(restored, originalBytes, "final undo");
			}
		}
		action_toolbar_redo(scope);
		requireSnapshot(expectedState(96, true), "final redo");
		requireMarker(0, "final redo");
		if (finalReference.isEmpty())
			throw QString("native indexed keyframe final redo missing reference");
		requireBytes(save(), finalReference, "final redo");
		const StringType filename = global::_app->project_file.ToStr();
		const QJsonArray originalTimelines = QJsonDocument::fromJson(finalReference).object().value("timelines").toArray();
		if (originalTimelines.size() != 3 || !project_load(scope, filename, true) || global::_app->project_changed)
			throw QString("native indexed keyframe project reopen failed");
		requireMarker(0, "reopen");
		const QByteArray reopened = save();
		requireSavedMarker(reopened, 0, "reopen");
		if (QJsonDocument::fromJson(reopened).object().value("timelines").toArray() != originalTimelines)
			throw QString("native indexed keyframe project reopen changed canonical timelines");
		std::fprintf(stderr, "native keyframe start index exact move scale collision history and reopen passed\n");
		std::fflush(stderr);
	}

	static void CheckNativeMatrixOrder(ScopeAny scope)
	{
		auto check = [](bool ok, const QString& message) {
			if (!ok)
				throw message;
		};
		auto cold = [] {
			global::_app->project_matrix_order_key = null_;
			global::_app->project_matrix_order_cache = null_;
		};
		auto trace = [&](const VarType& value) {
			check(value.IsArray(), "matrix dependency order missing");
			QVector<IntType> ids;
			const auto& a = value.Arr();
			for (IntType i = 0; i < a.Size(); ++i)
				ids.append(a.ValueRef(i).ToInt());
			check(ids.size() == ds_list_size(global::_app->project_timeline_list),
				"matrix order omitted timeline");
			return ids;
		};
		auto snapshot = [&] {
			QByteArray v;
			for (IntType id : Object::GetAll(ID_obj_timeline))
			{
				const auto* tl = ObjTypeOpt(obj_timeline, id);
				if (!tl || tl->type == e_tl_type_MODIFIER)
					continue;
				const QString label = QString("timeline %1 (%2)").arg(qint64(id)).arg(tl->name.ToStr().QStr());
				check(tl->matrix.IsMatrix(), label + QString(": expected native matrix, type %1").arg(int(tl->matrix.GetType())));
				check(tl->world_pos.IsVec(), label + QString(": expected native world vector, type %1").arg(int(tl->world_pos.GetType())));
				const auto& matrix = tl->matrix.Mat().matrix;
				const auto& position = tl->world_pos.Vec();
				check(position.size == 3, label + QString(": expected world vector dimension 3, got %1").arg(int(position.size)));
				v.append(reinterpret_cast<const char*>(&id), sizeof id);
				auto number = [&](const RealType& x) {
					check(std::isfinite(x), label + ": nonfinite native transform");
					v.append(reinterpret_cast<const char*>(&x), sizeof x);
				};
				for (const RealType& x : matrix.m)
					number(x);
				number(position.x);
				number(position.y);
				number(position.z);
				number(position.w);
			}
			return v;
		};
		auto dirty = [] {
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (auto* tl = ObjTypeOpt(obj_timeline, id))
					tl->update_matrix = true;
		};
		auto field = [](obj_timeline* tl, IntType vid, VarType value) {
			tl->value_default[vid] = value;
			tl->value[vid] = value;
		};
		auto attach = [&](IntType id) {
			auto* m = ObjTypeOpt(obj_timeline, new_tl(e_tl_type_MODIFIER));
			check(m != nullptr, "copy position modifier creation failed");
			m->modifier_type = e_modifier_COPY_POS;
			m->modifier_parent = id;
			tl_update(ScopeAny(m->id));
			tl_set_parent(ScopeAny(m->id), id);
			field(m, e_value_COPY_POS_BLEND, IntType(1));
			field(m, e_value_COPY_POS_X, true);
			field(m, e_value_COPY_POS_Y, false);
			field(m, e_value_COPY_POS_Z, false);
			field(m, e_value_COPY_POS_CHILD, false);
			field(m, e_value_COPY_POS_BEND, false);
			field(m, e_value_COPY_POS_OFFSET_X, IntType(0));
			return m;
		};

		for (int count : {8, 128, 512})
		{
			project_reset(scope);
			QVector<obj_timeline*> nodes, modifiers;
			QVector<IntType> ids;
			for (int i = 0; i < count; ++i)
			{
				auto* tl = ObjTypeOpt(obj_timeline, new_tl(e_tl_type_CAMERA));
				check(tl != nullptr, "native camera creation failed");
				tl->name = StringType(QString("chain-%1").arg(i));
				field(tl, e_value_POS_X, IntType(0));
				nodes.append(tl);
				ids.append(tl->id);
			}
			for (auto* tl : nodes)
				modifiers.append(attach(tl->id));
			auto* orphan = ObjTypeOpt(obj_timeline, new_tl(e_tl_type_CAMERA));
			check(orphan != nullptr, "native missing dependency fixture failed");
			tl_update_list(scope);
			check(ds_list_size(global::_app->project_timeline_list) >= 2 * count + 1,
				"native graph fixture missing modifier nodes");
			auto configure = [&](const QString& kind) {
				for (int i = 0; i < count; ++i)
				{
					field(nodes[i], e_value_POS_X, IntType(0));
					VarType target = null_;
					if (kind == "reverse" || kind == "cycle" || kind == "missing")
					{
						if (i + 1 < count)
							target = ids[i + 1];
						if (kind == "cycle" && i == 1)
							target = ids[0];
						if (kind == "missing" && i == count - 2)
							target = orphan->id;
						if (kind == "missing" && i == count - 1)
							target = IntType(-123456);
					}
					else if (kind == "forward" || kind == "duplicate")
					{
						if (i > 0)
							target = ids[i - 1];
						if (kind == "duplicate" && i == count - 1)
							target = ids[0];
					}
					else if (kind == "branch")
					{
						if (i + 1 < count)
							target = ids[std::min(count - 1, 2 * i + 1)];
					}
					field(modifiers[i], e_value_POS_TARGET, target);
					tl_modifier_apply(ids[i]);
				}
				if (kind == "reverse" || kind == "branch")
					field(nodes.last(), e_value_POS_X, IntType(7));
				else
					field(nodes.first(), e_value_POS_X, IntType(7));
				if (kind == "duplicate")
					tl_set_parent(ScopeAny(ids.last()), ids.first());
				if (kind == "missing")
					ds_list_delete_value(global::_app->tree_list, orphan->id);
				tl_update_list(scope);
				cold();
			};
			auto restore = [&](const QString& kind) {
				if (kind == "duplicate")
					tl_set_parent_root(ScopeAny(ids.last()));
				if (kind == "missing")
					ds_list_add({global::_app->tree_list, orphan->id});
				tl_update_list(scope);
				cold();
			};
			auto oracle = [&] {
				QVector<IntType> original, result;
				QSet<IntType> pending;
				QMap<IntType, QVector<IntType>> deps;
				QMap<IntType, IntType> parent;
				for (IntType i = 0; i < ds_list_size(global::_app->project_timeline_list); ++i)
				{
					const IntType id = DsList(global::_app->project_timeline_list).Value(i);
					original.append(id);
					pending.insert(id);
				}
				for (IntType id : original)
				{
					const auto* tl = ObjTypeOpt(obj_timeline, id);
					check(tl, "oracle timeline missing");
					const IntType p = tl->parent.ToInt();
					parent[id] = p;
					if (pending.contains(p))
						deps[id].append(p);
					int index = ids.indexOf(id);
					if (index < 0)
						for (int i = 0; i < modifiers.size(); ++i)
							if (modifiers[i]->id == id)
							{
								index = i;
								break;
							}
					if (index >= 0)
					{
						const IntType target = modifiers[index]->value.Value(e_value_POS_TARGET).ToInt();
						if (pending.contains(target))
							deps[id].append(target);
					}
				}
				auto appendReady = [&](IntType id) { result.append(id); pending.remove(id); };
				while (!pending.isEmpty())
				{
					bool progress = false;
					for (IntType id : original)
					{
						if (!pending.contains(id))
							continue;
						bool ready = true;
						for (IntType d : deps.value(id))
							if (pending.contains(d))
								ready = false;
						if (ready)
						{
							appendReady(id);
							progress = true;
						}
					}
					if (progress)
						continue;
					IntType cycle = -1, parentReady = -1, first = -1;
					for (IntType id : original)
					{
						if (!pending.contains(id))
							continue;
						if (first < 0)
							first = id;
						if (pending.contains(parent.value(id)))
							continue;
						if (parentReady < 0)
							parentReady = id;
						QVector<IntType> queue = deps.value(id);
						QSet<IntType> visited;
						for (int k = 0; k < queue.size(); ++k)
						{
							const IntType d = queue[k];
							if (!pending.contains(d) || visited.contains(d))
								continue;
							if (d == id)
							{
								cycle = id;
								break;
							}
							visited.insert(d);
							queue += deps.value(d);
						}
						if (cycle >= 0)
							break;
					}
					appendReady(cycle >= 0 ? cycle : parentReady >= 0 ? parentReady : first);
				}
				return result;
			};
			QStringList kinds{"reverse", "forward"};
			if (count == 128)
				kinds << "branch" << "cycle" << "duplicate" << "missing";
			for (const QString& kind : kinds)
			{
				configure(kind);
				const IntType n = ds_list_size(global::_app->project_timeline_list);
				const auto expected = oracle();
				check(trace(tl_update_matrix_order(n)) == expected, "cold native dependency order changed: " + kind);
				const VarType cachedKey = global::_app->project_matrix_order_key;
				check(trace(tl_update_matrix_order(n)) == expected &&
					global::_app->project_matrix_order_key == cachedKey, "warm native dependency order changed: " + kind);
				if (kind != "cycle" && kind != "missing")
				{
					dirty();
					cold();
					tl_update_matrix(scope);
					check(trace(global::_app->project_matrix_order_cache) == expected, "native matrix order changed: " + kind);
					if (kind != "duplicate")
						for (const auto* node : nodes)
							check(node->world_pos.Value(X_).ToReal() == 7, "native copy position failed: " + kind);
					const auto expectedMatrix = snapshot();
					dirty();
					cold();
					tl_update_matrix(scope);
					check(snapshot() == expectedMatrix &&
						trace(global::_app->project_matrix_order_cache) == expected, "native transform changed after cold rebuild: " + kind);
				}
				restore(kind);
			}
			if (count == 128)
			{
				configure("reverse");
				const auto before = Object::GetAll(ID_obj_timeline);
				auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
				check(bench != nullptr, "native cube bench unavailable");
				const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
				const VarType oldShape = bench->shape_type;
				bench->shape_type = e_shape_type_CUBE;
				global::_app->bench_tab = e_bench_tab_SHAPE;
				global::_app->setting_place_new = false;
				action_bench_create(scope, e_bench_button_CREATE);
				global::_app->bench_tab = oldTab;
				global::_app->setting_place_new = oldPlace;
				bench->shape_type = oldShape;
				obj_timeline* cube = nullptr;
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (!before.contains(id))
						if (auto* tl = ObjTypeOpt(obj_timeline, id); tl && tl->type == e_tl_type_CUBE)
							cube = tl;
				check(cube != nullptr, "native copy position render fixture cube missing");
				cube->name = StringType("constraint cube");
				const VarType cubeSave = cube->save_id;
				auto* modifier = attach(cube->id);
				field(cube, e_value_POS_X, IntType(0));
				field(modifier, e_value_POS_TARGET, ids.first());
				tl_modifier_apply(cube->id);
				tl_deselect_all();
				tl_update_list(scope);
				app_update_tl_edit(scope);
				project_update_counts();
				QTemporaryDir directory;
				check(directory.isValid(), "native matrix fixture directory missing");
				const QString filename = directory.filePath("matrix-order.miproject");
				global::_app->project_file = StringType(filename);
				global::_app->project_folder = StringType(directory.path());
				global::_app->project_name = StringType("matrix order");
				auto read = [&] {
					QFile f(filename);
					check(f.open(QIODevice::ReadOnly), "native matrix project file missing");
					const QByteArray data = f.readAll();
					check(QJsonDocument::fromJson(data).isObject(), "native matrix project not JSON");
					return data;
				};
				auto draw = [&](const QString& name) {
					const IntType surf = surface_require(null_, 128, 128);
					global::renderer_current = e_renderer_QUICK;
					global::render_lights = false;
					global::render_particles = false;
					global::render_effects = false;
					global::render_background = true;
					global::render_watermark = false;
					app_update_cameras(e_renderer_QUICK, false);
					render_start(scope, surf, null_, StringType("image"), IntType(128), IntType(128));
					render_low(scope);
					const IntType rendered = render_done();
					const QString path = directory.filePath(name + ".png");
					check(surface_save(rendered, StringType(path)), "native matrix render save failed");
					surface_free(rendered);
					const QImage image(path);
					check(image.size() == QSize(128, 128), "native matrix render dimensions invalid");
					return image.convertToFormat(QImage::Format_RGBA8888);
				};
				auto update = [&] {
					cold();
					dirty();
					tl_update_matrix(scope);
				};
				auto digest = [](const QByteArray& b) {
					return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex();
				};
				auto imageDigest = [](const QImage& image) {
					QCryptographicHash hash(QCryptographicHash::Sha256);
					for (int y = 0; y < image.height(); ++y)
						hash.addData(reinterpret_cast<const char*>(image.constScanLine(y)), image.width() * 4);
					return hash.result().toHex();
				};
				auto compareImage = [&](const QString& label, const QImage& a, const QImage& b) {
					check(a.size() == b.size() && a.format() == b.format(), label + ": image shape/format changed");
					int differing = 0, firstX = -1, firstY = -1;
					QRgb firstA = 0, firstB = 0;
					for (int y = 0; y < a.height(); ++y)
						for (int x = 0; x < a.width(); ++x)
							if (a.pixel(x, y) != b.pixel(x, y))
							{
								++differing;
								if (firstX < 0)
								{
									firstX = x;
									firstY = y;
									firstA = a.pixel(x, y);
									firstB = b.pixel(x, y);
								}
							}
					std::fprintf(stderr, "native matrix render %s differing=%d first=(%d,%d) pixel=%08x/%08x sha=%s/%s\n",
						qPrintable(label), differing, firstX, firstY, unsigned(firstA), unsigned(firstB),
						imageDigest(a).constData(), imageDigest(b).constData());
					std::fflush(stderr);
					return a == b && differing == 0;
				};
				auto compareBytes = [&](const QString& label, const QByteArray& a, const QByteArray& b) {
					int first = 0;
					while (first < std::min(a.size(), b.size()) && a[first] == b[first])
						++first;
					check(a == b, label + QString(": bytes differ at %1, sizes %2/%3 hashes %4/%5")
						.arg(first).arg(a.size()).arg(b.size())
						.arg(QString::fromLatin1(digest(a))).arg(QString::fromLatin1(digest(b))));
				};
				auto verifyCube = [&](const QString& label) {
					check(cube != nullptr, label + ": missing constrained cube");
					const RealType x = cube->world_pos.Value(X_).ToReal();
					check(x == 7, label + QString(": constrained world x expected 7 got %1").arg(x, 0, 'g', 17));
				};
				update();
				verifyCube("baseline before render");
				const auto rawTrace = trace(global::_app->project_matrix_order_cache);
				const auto rawTransforms = snapshot();
				const QString targetName = DsList(global::value_name_list).Value(e_value_POS_TARGET).ToStr().QStr();
				const QString cubeModifierSave = modifier->save_id.ToStr().QStr();
				const QString headSave = nodes.first()->save_id.ToStr().QStr();
				const QString tailSave = nodes.last()->save_id.ToStr().QStr();
				auto jsonRow = [&](const QByteArray& data, const QString& sid) {
					const auto rows = QJsonDocument::fromJson(data).object()["timelines"].toArray();
					for (const auto& row : rows)
						if (row.toObject()["id"].toString() == sid)
							return row.toObject();
					throw QString("native saved timeline missing: ") + sid;
				};
				struct AuthoredReference { QString modifier, owner, target; };
				QVector<AuthoredReference> references;
				QVector<obj_timeline*> authoredModifiers = modifiers;
				authoredModifiers.append(modifier);
				global::_app->timeline_marker = IntType(0);
				for (auto* m : authoredModifiers)
				{
					check(m && m->animated > 0 && ds_list_size(m->keyframe_list) == 0,
						"native modifier must be animated without existing authored keys");
					const VarType target = m->value.Value(e_value_POS_TARGET);
					const auto* owner = ObjTypeOpt(obj_timeline, m->parent.ToInt());
					check(owner != nullptr, "native modifier owner missing");
					QString targetSave;
					if (target != null_)
					{
						const auto* targetObject = ObjTypeOpt(obj_timeline, target.ToInt());
						check(targetObject != nullptr, "native modifier target missing");
						targetSave = targetObject->save_id.ToStr().QStr();
					}
					references.append({m->save_id.ToStr().QStr(), owner->save_id.ToStr().QStr(), targetSave});
					const auto* key = ObjTypeOpt(obj_keyframe, tl_keyframe_add(ScopeAny(m->id), IntType(0)));
					check(key && key->position == IntType(0) && key->value.Value(e_value_POS_TARGET) == target,
						"native frame zero modifier authoring lost target: " + references.last().modifier);
					// The edit path stores animated object references in frame values, not defaults.
					m->value_default[e_value_POS_TARGET] = null_;
					m->keyframe_value_cache_valid = false;
				}
				auto stableOrder = [&](const QVector<IntType>& order) {
					QStringList stable;
					for (IntType id : order)
					{
						const auto* tl = ObjTypeOpt(obj_timeline, id);
						check(tl != nullptr, "missing ordered native timeline");
						stable.append(tl->save_id.ToStr().QStr());
					}
					return stable;
				};
				auto verifyReferenceRows = [&](const QByteArray& data) {
					for (const auto& ref : references)
					{
						const auto row = jsonRow(data, ref.modifier);
						const auto frame = row["keyframes"].toObject()["0"].toObject();
						check(row["animated"].toBool() && row["parent"].toString() == ref.owner &&
							row["keyframes"].toObject().contains("0"),
							"saved native modifier frame/owner missing: " + ref.modifier);
						if (!ref.target.isEmpty())
							check(frame[targetName].toString() == ref.target,
								"saved native modifier frame target missing: " + ref.modifier);
						else
							check(!frame.contains(targetName) || frame[targetName].toString() == "null" || frame[targetName].isNull(),
								"unexpected saved frame target: " + ref.modifier);
						check(!row["default_values"].toObject().contains(targetName) ||
							row["default_values"].toObject()[targetName].toString() == "null" ||
							row["default_values"].toObject()[targetName].isNull(),
							"animated modifier still has default object target: " + ref.modifier);
					}
					std::fprintf(stderr, "native matrix persistence saved frame-zero modifier references count=%d cube=%s target=%s\n",
						references.size(), qPrintable(cubeModifierSave), qPrintable(headSave));
					std::fflush(stderr);
				};
				auto verifyNativeReferences = [&](const QString& phase) {
					for (const auto& ref : references)
					{
						const auto* m = ObjTypeOpt(obj_timeline, save_id_find(StringType(ref.modifier)).ToInt());
						const IntType owner = save_id_find(StringType(ref.owner)).ToInt();
						const IntType target = ref.target.isEmpty() ? IntType(null_) :
							save_id_find(StringType(ref.target)).ToInt();
						check(m && ObjTypeOpt(obj_timeline, owner) && m->parent == owner &&
							m->modifier_type == e_modifier_COPY_POS && ds_list_size(m->keyframe_list) == 1,
							phase + ": modifier parent/keyframe missing " + ref.modifier);
						const auto* key = ObjTypeOpt(obj_keyframe, DsList(m->keyframe_list).Value(0).ToInt());
						check(key && key->position == IntType(0) && (ref.target.isEmpty() ||
							ObjTypeOpt(obj_timeline, target)) && key->value.Value(e_value_POS_TARGET) == target &&
							m->value.Value(e_value_POS_TARGET) == target && m->value_default.Value(e_value_POS_TARGET) == null_,
							phase + ": modifier key/current/default reference mismatch " + ref.modifier);
						const auto* p = ObjTypeOpt(obj_timeline, owner);
						check(p->modifier_values_applied && p->value.Value(e_value_POS_TARGET) == target,
							phase + ": owner did not apply frame target " + ref.owner);
					}
					const auto* head = ObjTypeOpt(obj_timeline, save_id_find(StringType(headSave)).ToInt());
					const auto* tail = ObjTypeOpt(obj_timeline, save_id_find(StringType(tailSave)).ToInt());
					check(head && tail && head->world_pos.Value(X_).ToReal() == 7 &&
						tail->world_pos.Value(X_).ToReal() == 7, phase + ": chain endpoints no longer at x=7");
					std::fprintf(stderr, "native matrix persistence %s references=%d head_x=%.17g tail_x=%.17g cube_x=%.17g\n",
						qPrintable(phase), references.size(), head->world_pos.Value(X_).ToReal(),
						tail->world_pos.Value(X_).ToReal(), cube->world_pos.Value(X_).ToReal());
					std::fflush(stderr);
				};
				tl_modifier_update_values();
				update();
				verifyCube("baseline after native frame-zero authoring");
				check(trace(global::_app->project_matrix_order_cache) == rawTrace,
					"native animated frame authoring changed dependency order");
				compareBytes("native frame authoring actual transforms", rawTransforms, snapshot());
				verifyNativeReferences("authored frame-zero");
				const auto traceA = trace(global::_app->project_matrix_order_cache);
				const auto stableA = stableOrder(traceA);
				const auto transformsA = snapshot();
				const auto warmup = draw("initial-warm-up");
				verifyCube("baseline after renderer warm-up");
				compareBytes("baseline renderer warm-up transforms", transformsA, snapshot());
				const auto imageA = draw("a");
				compareImage("initial-first-warm-up-vs-reference", warmup, imageA);
				const auto imageRepeat = draw("a-repeat");
				verifyCube("baseline after repeat render");
				compareBytes("baseline after repeat render transforms", transformsA, snapshot());
				const bool repeatExact = compareImage("initial-render-repeat", imageA, imageRepeat);
				check(project_save(scope), "baseline native matrix project save failed");
				const auto bytesA = read();
				verifyReferenceRows(bytesA);
				update();
				verifyCube("baseline after save and cold transform");
				check(trace(global::_app->project_matrix_order_cache) == traceA, "baseline after save changed dependency order");
				compareBytes("baseline after save and cold transform", transformsA, snapshot());
				const auto imageAfterSave = draw("a-after-save");
				const bool saveExact = compareImage("initial-render-after-save", imageA, imageAfterSave);
				update();
				verifyCube("rebuilt after cold transform");
				check(trace(global::_app->project_matrix_order_cache) == traceA, "rebuilt visible cube dependency order changed");
				compareBytes("rebuilt actual native transforms", transformsA, snapshot());
				const auto imageB = draw("b");
				const bool rebuiltExact = compareImage("rebuilt-vs-original", imageA, imageB);
				const bool rebuiltAfterSaveExact = compareImage("rebuilt-vs-initial-after-save", imageAfterSave, imageB);
				check(project_save(scope), "rebuilt native matrix project save failed");
				compareBytes("rebuilt native matrix save", bytesA, read());
				update();
				verifyCube("initial return after rebuilt save");
				check(trace(global::_app->project_matrix_order_cache) == traceA, "return initial dependency order changed");
				compareBytes("return initial actual native transforms", transformsA, snapshot());
				const auto imageReturn = draw("a-return");
				const bool returnExact = compareImage("initial-return", imageA, imageReturn);
				check(repeatExact, "baseline repeated native renderer changed pixels without edits");
				check(saveExact, "baseline native renderer changed pixels after save/cold transform");
				check(returnExact, "baseline return native renderer changed pixels");
				check(rebuiltExact && rebuiltAfterSaveExact, "rebuilt native renderer pixels changed with exact dependency order and transforms");
				cube->hide = true;
				render_world_changed();
				check(!compareImage("hidden-cube-control", imageA, draw("hidden")),
					"native cube render control did not show the constrained cube");
				cube->hide = false;
				render_world_changed();
				check(project_load(scope, StringType(filename), true), "native matrix project reopen failed");
				tl_modifier_update_values();
				update();
				cube = ObjTypeOpt(obj_timeline, save_id_find(cubeSave).ToInt());
				verifyCube("reopened initial graph");
				verifyNativeReferences("reopened initial graph");
				const auto reopenedTrace = trace(global::_app->project_matrix_order_cache);
				check(stableOrder(reopenedTrace) == stableA, "reopened initial stable order changed");
				const auto reopenedTransforms = snapshot();
				update();
				verifyCube("reopened rebuilt graph");
				verifyNativeReferences("reopened rebuilt graph");
				check(trace(global::_app->project_matrix_order_cache) == reopenedTrace,
					"reopened rebuilt exact order changed");
				compareBytes("reopened rebuilt actual native transforms", reopenedTransforms, snapshot());
				const auto reopenedWarmup = draw("reopened-warm-up");
				verifyCube("reopened graph after renderer warm-up");
				const auto reopened = draw("reopened");
				compareImage("reopened-first-warm-up-vs-reference", reopenedWarmup, reopened);
				const auto reopenedRepeat = draw("reopened-repeat");
				verifyCube("reopened graph after stable render repeat");
				check(compareImage("reopened-render-repeat", reopened, reopenedRepeat),
					"reopened baseline renderer did not settle after warm-up");
				check(compareImage("reopened-native-graph", imageA, reopened) &&
					compareImage("reopened-native-graph-repeat", imageA, reopenedRepeat),
					"native reopened graph rendered pixels changed");
				check(project_save(scope), "native reopened matrix project save failed");
				compareBytes("native reopened matrix project saved bytes", bytesA, read());
				std::fprintf(stderr, "native matrix order exact render save and reopen passed\n");
				std::fflush(stderr);
			}
		}
		std::fprintf(stderr, "native matrix order exact traces and actual transforms passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeMatrixOrderTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_MATRIX_ORDER_TEST") == 1;
		static bool done = false;
		static QElapsedTimer deadline;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
		{
			done = true;
			std::fprintf(stderr, "native matrix order startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		auto* resource = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!resource || !resource->ready)
			return true;
		done = true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeMatrixOrder(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native matrix order failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "native matrix order failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void CheckNativePoseDefer(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		for (int count : {8,128})
		{
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model pose-defer directory missing");
			const QString project=directory.filePath("pose-defer.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("pose-defer");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(220,65,27,255));
			check(texture.save(directory.filePath("rig.png")), "native model pose-defer texture save failed");
			QJsonArray parts;
			for (int p=0; p<2; ++p)
			{
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"position",QJsonArray{(p%8)*3,(p/8)%8*3,0}}};
				if (p<3)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","pose-defer rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model pose-defer model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==2,"native imported model part count invalid");
			struct Pair { VarType parent,child,parentPart,childPart; };
			QVector<Pair> pairs;
			auto newRig=[&](){
				auto* rig=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(tempId)));
				check(rig&&rig->type==e_tl_type_MODEL&&rig->temp==tempId&&ds_list_size(rig->part_list)==2,"native repeated pose rig missing");
				return rig;
			};
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			auto firstPart=[&](obj_timeline* rig){
				auto* row=ObjTypeOpt(obj_timeline,DsList(rig->part_list).Value(0).ToInt());
				check(row&&row->model_part_name==StringType("joint-0"),"native first pose part missing");
				return row;
			};
			auto key=[&](obj_timeline* row,IntType frame,IntType vid,RealType value) {
				const IntType id=tl_keyframe_add(ScopeAny(row->id),frame);
				auto* k=ObjTypeOpt(obj_keyframe,id);
				check(k&&k->position==frame,"native inherited pose key missing");
				k->value[vid]=value;
			};
			for(int i=0;i<count;++i)
			{
				auto* parent=i==0?root:newRig();
				auto* child=newRig();
				tl_set_parent(ScopeAny(child->id),parent->id,-IntType(1),false,null_,false);
				check(child->parent==parent->id,"native inherited pose parent failed");
				child->inherit_pose=true;
				const RealType x=(i%16)*32;
				field(parent,e_value_POS_X,x);field(parent,e_value_POS_Z,(i/16)*32);
				field(child,e_value_POS_Y,12);
				auto* pp=firstPart(parent);
				auto* cp=firstPart(child);
				key(parent,0,e_value_POS_X,x);key(parent,8,e_value_POS_X,x+4);
				key(pp,0,e_value_POS_Z,0);key(pp,8,e_value_POS_Z,8);
				pairs.append({parent->save_id,child->save_id,pp->save_id,cp->save_id});
			}
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
			check(camera,"native pose benchmark camera missing");
			const VarType cameraSave=camera->save_id;
			field(camera,e_value_POS_X,50);field(camera,e_value_POS_Y,-180);field(camera,e_value_POS_Z,16);
			field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);field(camera,e_value_CAM_FOV,45);
			tl_deselect_all();tl_update_list(scope);project_update_counts();tl_update_length();
			auto lookup=[&](const VarType& id){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(id).ToInt());
				check(row,"native pose stable id missing");
				return row;
			};
			auto snapshot=[&]{
				QMap<QString,QByteArray> state;
				for(IntType id:Object::GetAll(ID_obj_timeline))
				{
					auto* row=ObjTypeOpt(obj_timeline,id);
					if(!row||(row->type!=e_tl_type_MODEL&&row->type!=e_tl_type_MODEL_PART))continue;
					check(row->matrix.IsMatrix()&&row->world_pos.IsVec(),"native pose transform uninitialized");
					QByteArray bytes;
					for(const auto x:row->matrix.Mat().matrix.m)
					{
						check(std::isfinite(x),"native pose matrix nonfinite");
						bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
					}
					const auto& p=row->world_pos.Vec();
					for(const auto x:{p.x,p.y,p.z,p.w})bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
					for(IntType vid=e_value_POS_X;vid<=e_value_SCA_Z;++vid)
					{
						const RealType v=row->value.Value(vid).ToReal();
						bytes.append(reinterpret_cast<const char*>(&v),sizeof v);
					}
					const bool dirty=row->update_matrix;
					const IntType flags=row->update_value_flags;
					bytes.append(reinterpret_cast<const char*>(&dirty),sizeof dirty);
					bytes.append(reinterpret_cast<const char*>(&flags),sizeof flags);
					state.insert(row->save_id.ToStr().QStr(),bytes);
				}
				check(state.size()==count*6,"native pose inventory changed");
				check(global::_app->project_inherit_pose_array.Size()==0,"native recursive pose array not cleared");
				return state;
			};
			auto update=[&](int frame){
				global::_app->timeline_marker_previous=global::_app->timeline_marker;
				global::_app->timeline_marker=frame;
				app_update_animate(scope,false,null_,true);
			};
			auto draw=[&](QString label){
				const IntType cameraId=lookup(cameraSave)->id;
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;
				global::render_active=StringType("image");global::render_view_current=null_;
				global::renderer_current=e_renderer_STANDARD;global::render_lights=true;global::render_particles=false;
				global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
				app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,cameraId,StringType("image"),320,180);
				render_high(scope);
				const IntType rendered=render_done();
				const QString path=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(path)),"native pose PNG save failed");
				surface_free(rendered);
				QImage image(path);
				check(image.size()==QSize(320,180),"native pose image size invalid");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			update(0);
			update(8);
			const auto inherited=snapshot();
			auto* firstChild=lookup(pairs.first().child);
			const auto inheritedZ=lookup(pairs.first().childPart)->world_pos.Value(Z_).ToReal();
			QVector<RealType> beforeZ;
			for(const auto& pair:pairs)
			{
				const auto parentZ=lookup(pair.parentPart)->world_pos.Value(Z_).ToReal();
				const auto childZ=lookup(pair.childPart)->world_pos.Value(Z_).ToReal();
				check(childZ==parentZ,"native inherited part did not follow authored parent pose");
				beforeZ.append(childZ);
			}
			QImage reference;
			if(count==8)
			{
				draw("warm");reference=draw("inherited");
				check(draw("inherited-repeat")==reference,"native inherited pose reference unstable");
			}
			firstChild->inherit_pose=false;
			firstChild->update_matrix=true;
			lookup(pairs.first().childPart)->update_matrix=true;
			update(0);update(8);
			check(lookup(pairs.first().childPart)->world_pos.Value(Z_).ToReal()==inheritedZ-8,"native inherited pose positive control failed");
			if(count==8)
				check(draw("without-inheritance")!=reference,"native inherited pose visual positive control failed");
			firstChild->inherit_pose=true;
			firstChild->update_matrix=true;lookup(pairs.first().childPart)->update_matrix=true;
			update(0);update(8);
			check(snapshot()==inherited,"native inheritance restore changed transforms");
			if(count==8)check(draw("restored")==reference,"native inherited pose restore changed pixels");
			if(count==128)
			{
				for(int i=0;i<pairs.size();i+=4)
				{
					lookup(pairs[i].child)->inherit_pose=false;
					lookup(pairs[i].child)->update_matrix=true;
					lookup(pairs[i].childPart)->update_matrix=true;
				}
				update(0);update(8);
				for(int i=0;i<pairs.size();++i)
					check(lookup(pairs[i].childPart)->world_pos.Value(Z_).ToReal()==beforeZ[i]-(i%4==0?8:0),
						"native mixed deferred and ordinary pose membership changed");
				for(int i=0;i<pairs.size();i+=4)
				{
					lookup(pairs[i].child)->inherit_pose=true;
					lookup(pairs[i].child)->update_matrix=true;
					lookup(pairs[i].childPart)->update_matrix=true;
				}
				update(0);update(8);
				check(snapshot()==inherited,"native mixed pose restore changed state");
			}
			QMap<int,QMap<QString,QByteArray>> expected;
			const auto historyPos=global::_app->history_pos,historyAmount=global::_app->history_amount;
			for(int rep=0;rep<2;++rep)
				for(int frame:{0,2,4,6,8,6,4,2})
				{
					update(frame);
					if(expected.contains(frame))check(snapshot()==expected[frame],"native reverse/forward scrub differs");
					else expected.insert(frame,snapshot());
				}
			update(8);
			check(global::_app->history_pos==historyPos&&global::_app->history_amount==historyAmount,"native pose scrub changed history");
			check(snapshot()==inherited,"native pose final state differs");
			check(project_save(scope),"native pose project save failed");
			auto read=[&]{QFile file(project);check(file.open(QIODevice::ReadOnly),"native pose save read failed");return file.readAll();};
			const auto bytes=read();
			check(project_load(scope,StringType(project),true),"native inherited pose reopen failed");
			for(const auto& pair:pairs)
			{
				auto* child=lookup(pair.child);
				check(child->inherit_pose>0&&child->parent==lookup(pair.parent)->id,"native pose inherit relationship not persisted");
			}
			update(0);update(8);
			check(snapshot()==inherited,"native reopened inherited pose matrices differ");
			check(project_save(scope)&&read()==bytes,"native reopened inherited pose save bytes changed");
			if(count==8)
			{
				draw("reopen-warm");
				check(draw("reopen")==reference&&draw("reopen-repeat")==reference,"native inherited pose reopen changed pixels");
			}
		}
		std::fprintf(stderr,"native inherited pose exact scrub, render, history-free save and reopen passed\n");
		std::fflush(stderr);
	}


	static void CheckNativePosePartIndex(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		for (int count : {8,128,1024})
		{
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model pose-part directory missing");
			const QString project=directory.filePath("pose-part.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("pose-part");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(220,65,27,255));
			check(texture.save(directory.filePath("rig.png")), "native model pose-part texture save failed");
			QJsonArray parts;
			for (int p=0; p<count; ++p)
			{
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"position",QJsonArray{(p%8)*3,(p/8)%8*3,0}}};
				if (p<3 || p%8==0)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","pose-part rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model pose-part model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==count,"native imported model part count invalid");
			auto* child=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(tempId)));
			check(child&&child->type==e_tl_type_MODEL&&ds_list_size(child->part_list)==count,
				"native inherited model root missing");
			tl_set_parent(ScopeAny(child->id),root->id,-IntType(1),false,null_,false);
			check(child->parent==root->id,"native inherited rig parent changed");
			child->inherit_pose=true;
			const VarType rootSave=root->save_id,childSave=child->save_id;
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			field(child,e_value_POS_X,32);
			auto key=[](obj_timeline* row,IntType frame){
				return ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(row->id),frame));
			};
			for(int frame:{0,8})
			{
				auto* k=key(root,frame);
				check(k&&k->position==frame,"native parent rig movement key missing");
				k->value[e_value_POS_X]=frame/2;
			}
			QVector<VarType> parentSaves,childSaves;
			for(IntType i=0;i<count;++i)
			{
				auto* pp=ObjTypeOpt(obj_timeline,DsList(root->part_list).Value(i).ToInt());
				auto* cp=ObjTypeOpt(obj_timeline,DsList(child->part_list).Value(i).ToInt());
				check(pp&&cp&&pp->model_part_name==cp->model_part_name,"native paired model timeline names differ");
				check(pp->model_part_name==StringType(QString("joint-%1").arg(i)),"native ordered part inventory changed");
				parentSaves.append(pp->save_id);childSaves.append(cp->save_id);
				for(int frame:{0,8})
				{
					auto* k=key(pp,frame);
					check(k&&k->position==frame,"native parent part animation key missing");
					k->value[e_value_POS_Z]=frame?(8+i%17):0;
					k->value[e_value_ROT_X]=frame?(i%9):0;
				}
			}
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
			check(camera,"native inherited part camera missing");
			const VarType cameraSave=camera->save_id;
			field(camera,e_value_POS_X,22);field(camera,e_value_POS_Y,-100);field(camera,e_value_POS_Z,12);
			field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);field(camera,e_value_CAM_FOV,45);
			tl_deselect_all();tl_update_list(scope);project_update_counts();tl_update_length();
			auto lookup=[&](const VarType& id){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(id).ToInt());
				check(row,"native inherited part stable id missing");
				return row;
			};
			auto snapshot=[&]{
				QMap<QString,QByteArray> state;
				for(IntType id:Object::GetAll(ID_obj_timeline))
				{
					auto* row=ObjTypeOpt(obj_timeline,id);
					if(!row||(row->type!=e_tl_type_MODEL&&row->type!=e_tl_type_MODEL_PART))continue;
					check(row->matrix.IsMatrix()&&row->world_pos.IsVec(),"native inherited part transform uninitialized");
					QByteArray bytes;
					for(const auto x:row->matrix.Mat().matrix.m)
					{
						check(std::isfinite(x),"native inherited part matrix nonfinite");
						bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
					}
					const auto& p=row->world_pos.Vec();
					for(const auto x:{p.x,p.y,p.z,p.w})bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
					for(IntType vid=e_value_POS_X;vid<=e_value_SCA_Z;++vid)
					{
						const RealType v=row->value.Value(vid).ToReal();
						bytes.append(reinterpret_cast<const char*>(&v),sizeof v);
					}
					const bool dirty=row->update_matrix;
					const IntType flags=row->update_value_flags;
					bytes.append(reinterpret_cast<const char*>(&dirty),sizeof dirty);
					bytes.append(reinterpret_cast<const char*>(&flags),sizeof flags);
					state.insert(row->save_id.ToStr().QStr(),bytes);
				}
				check(state.size()==2*count+2,"native inherited part inventory changed");
				return state;
			};
			auto update=[&](int frame){
				global::_app->timeline_marker_previous=global::_app->timeline_marker;
				global::_app->timeline_marker=frame;
				app_update_animate(scope,false,null_,true);
			};
			auto checkLookup=[&](bool indexed){
				PosePartIndex direct;
				for(const auto& saved:childSaves)
				{
					const auto& name=lookup(saved)->model_part_name;
					check(direct.Find(ScopeAny(root->id),name)==tl_part_find(ScopeAny(root->id),name),"native pose part lookup differs from direct original");
				}
				const auto entry=direct.lists.constFind(root->part_list);
				check(indexed?(entry!=direct.lists.constEnd()&&entry->indexed):
					(entry==direct.lists.constEnd()||!entry->indexed),"native pose part lookup adaptive path incorrect");
			};
			auto draw=[&](QString label){
				const IntType cameraId=lookup(cameraSave)->id;
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;
				global::render_active=StringType("image");global::render_view_current=null_;
				global::renderer_current=e_renderer_STANDARD;global::render_lights=true;global::render_particles=false;
				global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
				app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,cameraId,StringType("image"),320,180);
				render_high(scope);
				const IntType rendered=render_done();
				const QString path=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(path)),"native inherited part PNG save failed");
				surface_free(rendered);
				QImage image(path);
				check(image.size()==QSize(320,180),"native inherited part image size invalid");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			checkLookup(count>=128);
			update(0);update(8);
			const auto inherited=snapshot();
			const auto inheritedZ=lookup(childSaves.first())->world_pos.Value(Z_).ToReal();
			QImage reference;
			if(count==8||count==128)
			{
				draw("warm");reference=draw("inherited");
				check(draw("inherited-repeat")==reference,"native inherited part reference unstable");
			}
			child->inherit_pose=false;child->update_matrix=true;
			update(0);update(8);
			const auto noInheritance=snapshot();
			check(lookup(childSaves.first())->world_pos.Value(Z_).ToReal()!=inheritedZ,"native inherited part positive control failed");
			if(count==8||count==128)
				check(draw("without-inheritance")!=reference,"native inherited part visual positive control failed");
			child->inherit_pose=true;child->update_matrix=true;
			update(0);update(8);
			check(snapshot()==inherited,"native inherited part restore changed transforms");
			if(count==8||count==128)
				check(draw("restored")==reference,"native inherited part restore changed pixels");
			if(count==128||count==1024)
			{
				auto* pFirst=lookup(parentSaves.first()),*pLast=lookup(parentSaves.last()),
					*cLast=lookup(childSaves.last()),*cMissing=lookup(childSaves[count-2]);
				const VarType oldParent=pLast->model_part_name,oldChild=cLast->model_part_name,oldMissing=cMissing->model_part_name;
				pLast->model_part_name=pFirst->model_part_name;cLast->model_part_name=pFirst->model_part_name;
				cMissing->model_part_name=StringType("absent-joint");
				check(tl_part_find(ScopeAny(root->id),cLast->model_part_name)==pFirst->id&&
					tl_part_find(ScopeAny(root->id),cMissing->model_part_name)==null_,
					"native duplicate/missing pose part fixture wrong");
				checkLookup(true);
				update(0);update(8);
				const auto duplicate=snapshot();
				check(duplicate.value(childSaves[count-2].ToStr().QStr())==noInheritance.value(childSaves[count-2].ToStr().QStr()),
					"native absent pose part did not retain ordinary transform");
				pLast->model_part_name=oldParent;
				checkLookup(true);
				update(0);update(8);
				check(snapshot()==duplicate,"native first-wins duplicate pose changed transform");
				pLast->model_part_name=IntType(17);cLast->model_part_name=IntType(17);
				check(tl_part_find(ScopeAny(root->id),cLast->model_part_name)==pLast->id,"native numeric pose part fixture wrong");
				checkLookup(false);
				update(0);update(8);
				const auto numeric=snapshot();
				check(numeric.value(childSaves.last().ToStr().QStr())==inherited.value(childSaves.last().ToStr().QStr()),
					"native numeric fallback changed matching pose transform");
				pLast->model_part_name=oldParent;cLast->model_part_name=oldChild;cMissing->model_part_name=oldMissing;
				checkLookup(true);
				update(0);update(8);
				check(snapshot()==inherited,"native restored pose part identity changed");
				std::fprintf(stderr,"native pose part duplicate missing and numeric restore exact parts=%d\n",count);
				std::fflush(stderr);
			}
			QMap<int,QMap<QString,QByteArray>> expected;
			const auto historyPos=global::_app->history_pos,historyAmount=global::_app->history_amount;
			for(int rep=0;rep<2;++rep)
				for(int frame:{0,2,4,6,8,6,4,2})
				{
					update(frame);
					if(expected.contains(frame))check(snapshot()==expected[frame],"native forward/reverse pose scrub differs");
					else expected.insert(frame,snapshot());
				}
			update(8);
			check(global::_app->history_pos==historyPos&&global::_app->history_amount==historyAmount&&snapshot()==inherited,
				"native part scrub changed final state or history");
			check(project_save(scope),"native inherited part project save failed");
			auto read=[&]{QFile file(project);check(file.open(QIODevice::ReadOnly),"native inherited part save read failed");return file.readAll();};
			const auto bytes=read();
			check(project_load(scope,StringType(project),true),"native inherited part reopen failed");
			auto* loadedChild=lookup(childSave);
			check(loadedChild->inherit_pose>0&&loadedChild->parent==lookup(rootSave)->id,"native inherited rig relationship not persisted");
			update(0);update(8);
			check(snapshot()==inherited,"native reopened inherited part matrices differ");
			check(project_save(scope)&&read()==bytes,"native reopened inherited part save bytes changed");
			if(count==8||count==128)
			{
				draw("reopen-warm");
				check(draw("reopen")==reference&&draw("reopen-repeat")==reference,"native inherited part reopen changed pixels");
			}
		}
		std::fprintf(stderr,"native inherited pose part index exact transforms scrub render save reopen passed\n");
		std::fflush(stderr);
	}


	extern bool tl_update_flat_new_model_parts(ScopeAny self,VarType part,VarType par);

	static void CheckNativeFlatModelCreation(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		for (int fixture : {8,128,1024,-128})
		{
			const bool hierarchy=fixture<0;
			const int count=hierarchy?-fixture:fixture;
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model flat-create directory missing");
			const QString project=directory.filePath("flat-create.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("flat-create");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(220,65,27,255));
			check(texture.save(directory.filePath("rig.png")), "native model flat-create texture save failed");
			QJsonArray parts;
			for (int p=0; p<count; ++p)
			{
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"position",QJsonArray{(p%8)*3,(p/8)%8*3,0}}};
				if (p<3 || p%16==0)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			if(hierarchy)
			{
				QJsonObject parent=parts[0].toObject();
				parent["parts"]=QJsonArray{parts[1]};
				parts[0]=parent;parts.removeAt(1);
			}
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","flat-create rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model flat-create model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==count,"native imported model part count invalid");
			const VarType referenceSave=root->save_id;
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
			check(camera,"native flat model camera missing");
			const VarType cameraSave=camera->save_id;
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			field(camera,e_value_POS_X,7);field(camera,e_value_POS_Y,-80);field(camera,e_value_POS_Z,4);
			field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);field(camera,e_value_CAM_FOV,45);
			tl_deselect_all();tl_update_list(scope);project_update_counts();
			auto lookup=[&](const VarType& id){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(id).ToInt());
				check(row,"native model stable root missing");
				return row;
			};
			auto state=[&](obj_timeline* parent,bool matrices,bool runtimeFlags=true){
				check(parent&&parent->type==e_tl_type_MODEL&&ds_list_size(parent->part_list)==count,
					"native model creation inventory mismatch");
				QByteArray result;
				QDataStream out(&result,QIODevice::WriteOnly);
				QHash<IntType,IntType> order;
				QVector<obj_timeline*> rows;
				for(IntType i=0;i<count;++i)
				{
					auto* row=ObjTypeOpt(obj_timeline,DsList(parent->part_list).Value(i).ToInt());
					check(row&&row->type==e_tl_type_MODEL_PART&&row->part_of==parent->id&&row->temp==parent->temp,
						"native created model part owner/template mismatch");
					auto* m=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
					check(m&&m->name==row->model_part_name,"native created model part binding mismatch");
					order.insert(row->id,i);
					rows.append(row);
				}
				auto index=[&](IntType id){
					if(id==parent->id)return IntType(-1);
					check(order.contains(id),"native child parent/tree ID missing");
					return order.value(id);
				};
				auto tree=[&](obj_timeline* row){
					out<<qint64(ds_list_size(row->tree_list));
					for(IntType i=0;i<ds_list_size(row->tree_list);++i)
						out<<qint64(index(DsList(row->tree_list).Value(i).ToInt()));
				};
				tree(parent);
				if(runtimeFlags)out<<quint8(parent->modifier_values_applied)<<quint8(parent->update_matrix);
				for(auto* row:rows)
				{
					const auto* m=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
					out<<row->model_part_name.ToStr().QStr()<<row->display_name.ToStr().QStr()
						<<qint64(index(row->parent.ToInt()))<<qint64(row->lock_bend.ToInt())
						<<quint8(row->part_mixing_shapes)
						<<qint64(row->render_depth_current.ToInt())<<quint8(row->render_depth_custom_current>0);
					if(runtimeFlags)out<<quint8(row->update_matrix)<<qint64(row->update_value_flags)<<quint8(row->keyframe_value_cache_valid);
					tree(row);
					for(IntType vid=0;vid<e_value_type_amount;++vid)
						out<<quint8(row->value_type.BoolValue(vid));
					qint64 vertices=0,indices=0;
					if(m->shape_list!=null_)
						for(IntType i=0;i<ds_list_size(m->shape_list);++i)
						{
							const IntType shape=DsList(m->shape_list).Value(i).ToInt();
							const auto* vb=FindVertexBuffer(DsMap(row->model_shape_vbuffer_map).Value(shape).ToInt());
							if(vb){vertices+=vb->numVertices;indices+=vb->numIndices;}
						}
					out<<vertices<<indices;
					if(matrices)
					{
						check(row->matrix.IsMatrix()&&row->world_pos.IsVec(),"native model transform missing");
						for(const auto x:row->matrix.Mat().matrix.m)
						{
							check(std::isfinite(x),"native created matrix nonfinite");
							out.writeRawData(reinterpret_cast<const char*>(&x),sizeof x);
						}
						const auto& p=row->world_pos.Vec();
						for(const auto x:{p.x,p.y,p.z,p.w})out.writeRawData(reinterpret_cast<const char*>(&x),sizeof x);
					}
				}
				check(out.status()==QDataStream::Ok,"native model semantic snapshot write failed");
				return result;
			};
			auto update=[&]{
				tl_update_list(scope);project_update_counts();
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
				tl_update_matrix(scope);
			};
			auto draw=[&](QString label){
				const IntType id=lookup(cameraSave)->id;
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;
				global::render_active=StringType("image");global::render_view_current=null_;
				global::renderer_current=e_renderer_STANDARD;global::render_lights=true;global::render_particles=false;
				global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
				const IntType authoredSkin=save_id_find(skinSave).ToInt();
				const auto* loadedSkin=ObjTypeOpt(obj_resource,authoredSkin);
				check(loadedSkin&&loadedSkin->ready&&loadedSkin->model_texture!=null_&&sprite_exists(loadedSkin->model_texture),
					"native flat model authored skin missing");
				int shapes=0,visible=0;
				qint64 vertices=0,indices=0;
				QVector<IntType> rows;
				for(IntType tlId:Object::GetAll(ID_obj_timeline))
				{
					auto* row=ObjTypeOpt(obj_timeline,tlId);
					if(!row||row->type!=e_tl_type_MODEL_PART)continue;
					const auto* part=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
					if(!part||part->shape_list==null_||ds_list_size(part->shape_list)==0)continue;
					const IntType previous=row->model_part_shape_tex.Size();
					tl_update_render_res(ScopeAny(tlId));
					const IntType current=row->model_part_shape_tex.Size();
					const IntType tex=row->model_part_shape_tex.Value(0).ToInt();
					const IntType shape=DsList(part->shape_list).Value(0).ToInt();
					const auto* vb=FindVertexBuffer(DsMap(row->model_shape_vbuffer_map).Value(shape).ToInt());
					const bool hidden=row->hide>0, renderVisible=tl_get_render_visible(ScopeAny(tlId))>0;
					std::fprintf(stderr,"FLAT_MODEL_RENDER_PART %s name=%s hidden=%d visible=%d textures=%lld/%lld tex=%lld diffuse=%lld vertices=%lld indices=%lld world=(%.6f %.6f %.6f)\n",
						qPrintable(label),qPrintable(row->model_part_name.ToStr().QStr()),int(hidden),int(renderVisible),
						(long long)previous,(long long)current,(long long)tex,(long long)row->render_res_diffuse.ToInt(),
						(long long)(vb?vb->numVertices:0),(long long)(vb?vb->numIndices:0),
						row->world_pos.Value(X_).ToReal(),row->world_pos.Value(Y_).ToReal(),row->world_pos.Value(Z_).ToReal());
					std::fflush(stderr);
					check(row->render_res_diffuse==authoredSkin&&current==ds_list_size(part->shape_list)&&
						tex==loadedSkin->model_texture&&sprite_exists(tex)&&vb&&vb->completed&&vb->numVertices>0&&vb->numIndices>0,
						"native flat model actual shape texture/geometry missing");
					check(renderVisible!=hidden,"native flat model shape visibility did not follow native hide");
					++shapes;if(renderVisible)++visible;vertices+=vb->numVertices;indices+=vb->numIndices;
					rows.append(tlId);
				}
				const int expectedShapes=3+(count-1)/16;
				check(shapes>=expectedShapes&&vertices>0&&indices>0,"native flat model shape inventory missing");
				app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,id,StringType("image"),320,180);
				render_high(scope);
				const IntType rendered=render_done();
				check(global::cam_from.RealValue(X_)==7&&global::cam_from.RealValue(Y_)==-80&&
					global::cam_from.RealValue(Z_)==4&&global::cam_to.RealValue(Y_)>global::cam_from.RealValue(Y_),
					"native flat model framing camera transform invalid");
				const auto center=point3D_project(point3D(IntType(7),IntType(4),IntType(4)),
					global::view_proj_matrix,IntType(320),IntType(180));
				check(!global::point3D_project_error&&center.RealValue(X_)>0&&center.RealValue(X_)<320&&
					center.RealValue(Y_)>0&&center.RealValue(Y_)<180,"native flat model center outside framing camera");
				int nativeVisible=0;
				for(IntType tlId:rows)
				{
					const auto* row=ObjTypeOpt(obj_timeline,tlId);
					check(row&&bool(row->render_visible>0)==!(row->hide>0),"native flat model actual render visibility mismatch");
					if(row->render_visible>0)++nativeVisible;
				}
				check(nativeVisible==visible,"native flat model visible shape count changed during render");
				const QString path=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(path)),"native new flat model PNG save failed");
				surface_free(rendered);
				QImage image(path);
				check(image.size()==QSize(320,180),"native new flat model image size invalid");
				const auto rgba=image.convertToFormat(QImage::Format_RGBA8888);
				QCryptographicHash hash(QCryptographicHash::Sha256);
				QSet<QRgb> colors;
				for(int y=0;y<rgba.height();++y)
				{
					hash.addData(reinterpret_cast<const char*>(rgba.constScanLine(y)),rgba.width()*4);
					for(int x=0;x<rgba.width();++x)colors.insert(rgba.pixel(x,y));
				}
				std::fprintf(stderr,"FLAT_MODEL_RENDER %s shapes=%d visible=%d vertices=%lld indices=%lld center=(%.6f %.6f) colors=%d center_pixel=%08x sha=%s\n",
					qPrintable(label),shapes,nativeVisible,(long long)vertices,(long long)indices,center.RealValue(X_),center.RealValue(Y_),
					colors.size(),unsigned(rgba.pixel(160,90)),hash.result().toHex().constData());
				std::fflush(stderr);
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return rgba;
			};
			update();
			const QByteArray baselineMatrix=state(root,true),baselinePersisted=state(root,true,false);
			QImage reference;
			if(count==128&&!hierarchy)
			{
				draw("warm");reference=draw("reference");
				check(draw("reference-repeat")==reference,"native initial model reference unstable");
			}
			tl_deselect_all();action_tl_hide(scope,root->id);
			check(root->hide>0,"native flat model root hide action failed");
			for(IntType i=0;i<count;++i)
			{
				const auto* row=ObjTypeOpt(obj_timeline,DsList(root->part_list).Value(i).ToInt());
				check(row&&row->hide>0,"native flat model recursive child hide action failed");
			}
			if(count==128&&!hierarchy)
			{
				const auto hidden=draw("hidden");
				check(draw("hidden-repeat")==hidden,"native flat model hidden reference unstable");
				int differing=0;
				for(int y=0;y<hidden.height();++y)
					for(int x=0;x<hidden.width();++x)
						if(hidden.pixel(x,y)!=reference.pixel(x,y))++differing;
				std::fprintf(stderr,"FLAT_MODEL_POSITIVE differing_pixels=%d\n",differing);
				std::fflush(stderr);
				check(differing>0&&hidden!=reference,"native flat model visible positive control failed");
			}
			auto verifyFlat=[&](obj_timeline* row){
				if(!hierarchy)
				{
					check(ds_list_size(row->tree_list)==count,"native flat model tree count changed");
					for(IntType i=0;i<count;++i)
						check(DsList(row->tree_list).Value(i)==DsList(row->part_list).Value(i),
							"native flat model order changed");
				}
			};
			const auto beforeGuard=state(root,false);
			const bool hit=tl_update_flat_new_model_parts(ScopeAny(root->id),idVar(root->temp,model_file),root->id);
			check(hit==(!hierarchy&&count>=128),"native flat model construction guard incorrect");
			if(!hit)check(state(root,false)==beforeGuard,"native rejected flat guard mutated model");
			verifyFlat(root);update();
			check(state(root,true)==baselineMatrix,"native guarded flat binding changed original model state");
			tl_update_part_list(ScopeAny(root->id),idVar(root->temp,model_file),root->id);
			verifyFlat(root);update();
			check(state(root,true)==baselineMatrix,"native original model binding differs from guarded construction");
			const auto hp=global::_app->history_pos,ha=global::_app->history_amount;
			auto* final=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(tempId)));
			check(final&&final->temp==tempId&&global::_app->history_pos==hp&&global::_app->history_amount==ha,
				"native model creation changed history");
			verifyFlat(final);update();
			check(state(final,true)==baselineMatrix,"native model final candidate state changed");
			if(count==128&&!hierarchy)
				check(draw("candidate")==reference,"native model creation rendered pixels changed");
			if(count==128&&!hierarchy)
			{
				const auto modelFile=idVar(final->temp,model_file);
				const IntType last=DsList(final->tree_list).Value(count-1).ToInt();
				tl_set_parent(ScopeAny(last),final->id,IntType(0),false,null_,false);
				const auto reordered=state(final,false);
				check(!tl_update_flat_new_model_parts(ScopeAny(final->id),modelFile,final->id)&&state(final,false)==reordered,
					"native reordered model incorrectly took flat construction shortcut");
				tl_update_part_list(ScopeAny(final->id),modelFile,final->id);
				verifyFlat(final);update();
				check(state(final,true)==baselineMatrix,"native reordered model fallback did not restore original hierarchy");
				const IntType attachment=new_tl(e_tl_type_FOLDER);
				tl_set_parent(ScopeAny(attachment),final->id,-IntType(1),false,null_,false);
				check(!tl_update_flat_new_model_parts(ScopeAny(final->id),modelFile,final->id)&&
					DsList(final->tree_list).Value(count)==attachment,"native attached model incorrectly took flat shortcut");
				tl_update_part_list(ScopeAny(final->id),modelFile,final->id);
				check(DsList(final->tree_list).Value(0)==attachment&&
					ObjTypeOpt(obj_timeline,attachment)->parent==final->id,"native attached model fallback moved attachment incorrectly");
				tl_remove_clean(ScopeAny(attachment));instance_destroy(ScopeAny(attachment));
				verifyFlat(final);update();
				check(state(final,true)==baselineMatrix,"native attachment fallback changed model state");
				std::fprintf(stderr,"FLAT_MODEL_FALLBACK reordered attachment exact\n");
				std::fflush(stderr);
			}
			const auto finalSave=final->save_id;
			check(project_save(scope),"native model creation project save failed");
			auto read=[&]{QFile f(project);check(f.open(QIODevice::ReadOnly),"native model project read failed");return f.readAll();};
			const auto bytes=read();
			check(project_load(scope,StringType(project),true),"native created model reopen failed");
			final=lookup(finalSave);
			verifyFlat(final);
			check(state(final,true,false)==baselinePersisted,"native created model reopen changed transforms/semantic hierarchy");
			check(project_save(scope)&&read()==bytes,"native created model reopen changed saved bytes");
			if(count==128&&!hierarchy)
			{
				draw("reopen-warm");
				check(draw("reopen")==reference&&draw("reopen-repeat")==reference,"native created model reopen changed pixels");
			}
		}
		std::fprintf(stderr,"native flat model creation exact hierarchy transforms render fallback and reopen passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeFlatModelCreationTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_FLAT_MODEL_CREATION_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native flat model startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeFlatModelCreation(scope);project_reset(scope);qApp->exit(0);
		}catch(const QString& error){
			std::fprintf(stderr,"native flat model creation failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		}catch(const std::exception& error){
			std::fprintf(stderr,"native flat model creation failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeSceneryPartRoot(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QVector<QString> palette;
		QVector<VarType> tltypes;
		for(const QString& name:{QString("minecraft:chest[facing=north,type=single,waterlogged=false]"),
			QString("minecraft:trapped_chest[facing=north,type=single,waterlogged=false]"),
			QString("minecraft:ender_chest[facing=north,waterlogged=false]"),
			QString("minecraft:oak_trapdoor[facing=north,half=bottom,open=false,powered=false,waterlogged=false]"),
			QString("minecraft:barrel[facing=north,open=false]"),
			QString("minecraft:lever[face=floor,facing=north,powered=false]"),
			QString("minecraft:oak_fence_gate[facing=north,in_wall=false,open=false,powered=false]")})
		{
			const ArrType parsed=builder_read_block_state(StringType(name));
			const auto* block=ObjTypeOpt(obj_block,parsed.Value(0).ToInt());
			if(!block||!(block->timeline>0)||block->tl_type==STR(0)||tltypes.contains(block->tl_type))continue;
			palette.append(name);tltypes.append(block->tl_type);
			if(palette.size()==2)break;
		}
		check(palette.size()==2,"native animated scenery block palette missing two genuine extraction types");
		std::fprintf(stderr,"SCENERY_REBIND_PALETTE %s %s\n",qPrintable(palette[0]),qPrintable(palette[1]));
		for(int fixture:{8})
		{
			project_reset(scope);
			const int count=fixture<0?0:fixture;
			const int width=count<=8?16:64,length=count?((count+(width/2)-1)/(width/2))*2:16;
			QTemporaryDir directory(QDir::tempPath()+QString("/scenery-rebind-%1-XXXXXX").arg(fixture));
			check(directory.isValid(),"native scenery ownership directory missing");
			if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_SCENERY_PART_ROOT")==1)directory.setAutoRemove(false);
			const QString project=directory.filePath("scenery.miproject"),source=directory.filePath("fixture.schem");
			global::_app->project_folder=StringType(directory.path());global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("scenery rebind");
			QByteArray nbt,data;
			for(int y=0;y<2;++y)for(int z=0;z<length;++z)for(int x=0;x<width;++x)
			{
				int p=0;
				if(y==0)p=1;
				else if(!(x%2)&&!(z%2))
				{
					const int n=x/2+(z/2)*(width/2);
					if(n<count)p=n%8==0?3:2;
				}
				data.append(char(p));
			}
			QDataStream out(&nbt,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](quint8 type,const QByteArray& value){out<<type;name(value);};
			tag(10,"Schematic");tag(2,"Width");out<<qint16(width);tag(2,"Length");out<<qint16(length);tag(2,"Height");out<<qint16(2);
			tag(3,"Version");out<<qint32(2);tag(3,"DataVersion");out<<qint32(3700);tag(3,"PaletteMax");out<<qint32(4);
			tag(10,"Palette");tag(3,"minecraft:air");out<<qint32(0);tag(3,"minecraft:stone");out<<qint32(1);
			tag(3,palette[0].toUtf8());out<<qint32(2);tag(3,palette[1].toUtf8());out<<qint32(3);out<<quint8(0);
			tag(7,"BlockData");out<<qint32(data.size());check(out.writeRawData(data.constData(),data.size())==data.size(),"native scenery NBT write failed");
			tag(11,"Offset");out<<qint32(3)<<qint32(0)<<qint32(0)<<qint32(0);
			tag(10,"Metadata");out<<quint8(0);tag(9,"BlockEntities");out<<quint8(10)<<qint32(0);
			tag(9,"Entities");out<<quint8(10)<<qint32(0);out<<quint8(0);
			check(out.status()==QDataStream::Ok&&Gzip::Compress(nbt,source)&&QFileInfo(source).size()<50*1024,
				"native compact scenery rebind source generation failed");
			auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native scenery file read failed");return f.readAll();};
			auto write=[&](const QString& path,const QByteArray& bytes){QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native scenery file write failed");};
			const QByteArray sourceBytes=read(source);
			auto* res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));
			check(res,"native scenery resource missing");const VarType resSave=res->save_id;
			res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;
			res_load(ScopeAny(res->id));project_reset_loaded(scope);
			check(res->ready&&res->block_meshes.Size()>0,"native scenery resource not loaded");
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native scenery bench missing");
			const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,
				replace=global::_app->setting_scenery_replace_ground;
			const auto before=Object::GetAll(ID_obj_timeline);
			bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;
			global::_app->setting_scenery_replace_ground=false;action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
			obj_timeline* root=nullptr;
			for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
				if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
			check(root,"native scenery root missing");
			const VarType rootSave=root->save_id;
			auto lookup=[&](const VarType& save){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(save).ToInt());check(row,"native scenery stable row missing");return row;
			};
			auto resource=[&]{
				auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native scenery resource not ready");return row;
			};
			auto rootCount=[&]{const auto* row=lookup(rootSave);return ds_list_valid(row->part_list)?ds_list_size(row->part_list):IntType(0);};
			auto srcCount=[&]{const auto* row=resource();return ds_list_valid(row->scenery_tl_list)?ds_list_size(row->scenery_tl_list):IntType(0);};
			check(rootCount()==count&&srcCount()==count,QString("native ordinary animated scenery extraction expected=%1 root=%2 source=%3").arg(count).arg(rootCount()).arg(srcCount()));
			auto partAt=[&](IntType p){
				auto* row=ObjTypeOpt(obj_timeline,DsList(lookup(rootSave)->part_list).Value(p).ToInt());
				check(row&&row->part_of==lookup(rootSave)->id,"native scenery part binding missing");return row;
			};
			QVector<VarType> oldIds;
			for(IntType i=0;i<rootCount();++i)oldIds.append(partAt(i)->save_id);
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));check(camera,"native scenery camera missing");
			const VarType cameraSave=camera->save_id;
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			field(camera,e_value_POS_X,width*8.0);field(camera,e_value_POS_Y,-std::max(width,length)*24.0);
			field(camera,e_value_POS_Z,18);field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);
			field(camera,e_value_CAM_FOV,45);global::_app->project_render_distance=4096;
			VarType keeperSave=null_,attachmentSave=null_;
			if(count>0)
			{
				RealType sy=resource()->scenery_size.Value(Y_).ToReal()*block_size_;
				for(IntType p=0;p<rootCount()&&keeperSave==null_;++p)
				{
					auto* row=partAt(p);
					for(IntType i=0;i<srcCount();++i)
					{
						auto* src=ObjTypeOpt(obj_block_tl,DsList(resource()->scenery_tl_list).Value(i).ToInt());
						const auto* block=src?ObjTypeOpt(obj_block,src->block.ToInt()):nullptr;
						if(!block||block->tl_type!=tltypes[0])continue;
						if(std::abs(row->value_default.ValueRef(e_value_POS_X).ToReal()-src->position.Value(Y_).ToReal())<.01&&
							std::abs(row->value_default.ValueRef(e_value_POS_Y).ToReal()-(sy-src->position.Value(X_).ToReal()))<.01&&
							std::abs(row->value_default.ValueRef(e_value_POS_Z).ToReal()-src->position.Value(Z_).ToReal())<.01)
						{keeperSave=row->save_id;break;}
					}
				}
				check(keeperSave!=null_,"native retained animated scenery row missing");
				auto* keeper=lookup(keeperSave);
				auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(keeper->id),IntType(4)));
				check(key,"native scenery authored key missing");
				key->value[e_value_POS_X]=keeper->value_default.ValueRef(e_value_POS_X).ToReal()+1;
				auto* attachment=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_FOLDER));
				check(attachment,"native scenery authored attachment missing");
				attachment->name=StringType("authored attachment");tl_set_parent(ScopeAny(attachment->id),keeper->id);attachmentSave=attachment->save_id;
			}
			auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();
				for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
				tl_update_matrix(scope);};
			auto snapshot=[&](bool stable){
				QByteArray bytes;QDataStream stream(&bytes,QIODevice::WriteOnly);
				auto identity=[&](obj_timeline* row){
					if(stable)stream<<row->save_id.ToStr().QStr();
					stream<<row->name.ToStr().QStr()<<qint64(row->type.ToInt())<<row->block_name.ToStr().QStr()<<row->model_name.ToStr().QStr();
					for(IntType v=e_value_POS_X;v<=e_value_POS_Z;++v)stream<<double(row->value_default.ValueRef(v).ToReal());
					for(int v=0;v<16;++v)stream<<double(row->matrix_render.Real(v));
					for(int v=0;v<3;++v)stream<<double(row->world_pos.Value(v).ToReal());
					stream<<qint64(ds_list_size(row->keyframe_list));
					for(IntType i=0;i<ds_list_size(row->keyframe_list);++i)
					{
						const auto* k=ObjTypeOpt(obj_keyframe,DsList(row->keyframe_list).Value(i).ToInt());
						check(k,"native scenery key missing");
						stream<<double(k->position)<<double(k->value.Value(e_value_POS_X).ToReal());
					}
				};
				std::function<void(obj_timeline*)> tree=[&](obj_timeline* row){
					identity(row);stream<<qint64(ds_list_size(row->tree_list));
					for(IntType c=0;c<ds_list_size(row->tree_list);++c)
					{
						auto* child=ObjTypeOpt(obj_timeline,DsList(row->tree_list).Value(c).ToInt());
						check(child&&child->parent==row->id,"native scenery child tree changed");tree(child);
					}
				};
				stream<<qint64(rootCount());
				for(IntType p=0;p<rootCount();++p)tree(partAt(p));
				return bytes;
			};
			auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");
				global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
				global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;
				global::render_watermark=false;global::render_hidden=false;app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,lookup(cameraSave)->id,StringType("image"),320,180);render_high(scope);
				const IntType rendered=render_done();const QString png=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(png)),"native scenery frame save failed");surface_free(rendered);
				QImage image(png);check(image.size()==QSize(320,180),"native scenery render dimensions wrong");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			QVector<VarType> directIds,nestedIds;
			QHash<QString,QString> nestedOwner;
			VarType blockSave=null_,modelPartSave=null_;
			for(IntType i=0;i<rootCount();++i)
			{
				auto* row=partAt(i);directIds.append(row->save_id);
				if(row->type==e_tl_type_BLOCK)blockSave=row->save_id;
				else if(row->type==e_tl_type_SPECIAL_BLOCK)
				{
					check(ds_list_valid(row->part_list),"native scenery special block model list missing");
					for(IntType j=0;j<ds_list_size(row->part_list);++j)
					{
						auto* child=ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(j).ToInt());
						check(child&&child->type==e_tl_type_MODEL_PART&&child->part_of==row->id,"native nested scenery model binding missing");
						nestedIds.append(child->save_id);nestedOwner.insert(child->save_id.ToStr().QStr(),row->save_id.ToStr().QStr());
						modelPartSave=child->save_id;
					}
				}
			}
			check(directIds.size()==8&&nestedIds.size()>=2&&blockSave!=null_&&modelPartSave!=null_,"native ownership fixture missing both direct animated block and nested model parts");
			auto relations=[&](const char* label){
				const IntType rootId=lookup(rootSave)->id;
				int directOk=0,nestedOk=0;
				for(const auto& id:directIds)
				{
					auto* row=lookup(id);
					check(row->part_of==rootId&&row->parent==rootId,"native direct scenery parent or part_of lost");
					directOk+=row->part_root==rootId;
				}
				for(const auto& id:nestedIds)
				{
					auto* row=lookup(id);auto* owner=lookup(StringType(nestedOwner.value(id.ToStr().QStr())));
					check(row->type==e_tl_type_MODEL_PART&&row->part_of==owner->id,"native nested scenery part_of lost");
					nestedOk+=row->part_root==rootId;
				}
				auto* attachment=lookup(attachmentSave);
				check(attachment->parent==lookup(keeperSave)->id&&attachment->part_of==null_&&attachment->part_root==null_,
					"native authored attachment incorrectly classified as generated scenery part");
				const auto* modelPart=lookup(modelPartSave);
				const auto* owner=ObjTypeOpt(obj_timeline,modelPart->part_root.ToInt());
				const bool selectedOwner=owner&&owner->id==rootId&&owner->type==e_tl_type_SCENERY&&owner->temp==lookup(rootSave)->temp;
				std::fprintf(stderr,"SCENERY_PART_ROOT_RUNTIME %s direct=%d/%d nested=%d/%d selected_owner=%d\n",label,directOk,int(directIds.size()),nestedOk,int(nestedIds.size()),int(selectedOwner));std::fflush(stderr);
				return directOk==directIds.size()&&nestedOk==nestedIds.size()&&selectedOwner;
			};
			auto document=[&](const QByteArray& bytes){
				QJsonParseError error;const auto parsed=QJsonDocument::fromJson(bytes,&error);
				check(error.error==QJsonParseError::NoError&&parsed.isObject(),"native ownership project JSON invalid");return parsed.object();
			};
			auto persisted=[&](const QByteArray& bytes,const char* label){
				const auto rows=document(bytes).value("timelines").toArray();
				QSet<QString> ids;for(const auto& id:directIds)ids.insert(id.ToStr().QStr());for(const auto& id:nestedIds)ids.insert(id.ToStr().QStr());
				int roots=0,found=0;
				for(const auto& value:rows)
				{
					const auto row=value.toObject();
					if(!ids.contains(row.value("id").toString()))continue;
					++found;if(row.value("part_root").toString()==rootSave.ToStr().QStr())++roots;
				}
				check(found==ids.size(),"native ownership saved timeline inventory changed");
				std::fprintf(stderr,"SCENERY_PART_ROOT_SAVED %s owners=%d/%d\n",label,roots,found);std::fflush(stderr);
				return roots==found;
			};
			auto createBlocked=[&](const char* label){
				history_clear(scope);tl_deselect_all();tl_select(ScopeAny(lookup(blockSave)->id));app_update_tl_edit(scope);
				check(global::tl_edit==lookup(blockSave)->id&&!lookup(blockSave)->has_temp,"native direct animated block selection invalid");
				const auto templateCount=Object::GetAll(ID_obj_template).size();
				action_tl_create_temp(scope);
				const bool blocked=!lookup(blockSave)->has_temp&&global::_app->history_amount==0&&Object::GetAll(ID_obj_template).size()==templateCount;
				std::fprintf(stderr,"SCENERY_PART_ROOT_CREATE %s blocked=%d created=%d history=%lld\n",label,int(blocked),
					int(lookup(blockSave)->has_temp>0),(long long)global::_app->history_amount);std::fflush(stderr);
				if(!blocked)
				{
					check(lookup(blockSave)->has_temp&&global::_app->history_amount==1&&Object::GetAll(ID_obj_template).size()==templateCount+1,
						"native unexpected template creation side effect");
					const auto* entry=ObjTypeOpt(obj_history,global::_app->history.Value(0).ToInt());
					check(entry&&entry->script==ID_action_tl_create_temp,"native unintended template creation history wrong");
					action_toolbar_undo(scope);check(!lookup(blockSave)->has_temp,"native owned template creation undo failed");
				}
				tl_deselect_all();app_update_tl_edit(scope);return blocked;
			};
			auto reload=[&]{
				auto* r=resource();global::res_edit=r->id;history_clear(scope);
				action_res_block_settings(scope,r->scenery_tl_all_types,r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,
					r->scenery_filter_enabled,r->scenery_filter_mode,array_copy_1d(r->scenery_filter_array));
				check(resource()==r&&!load_active(),"native ownership resource reload not complete");
				check(global::_app->history_pos==0&&global::_app->history_amount==1,"native ownership reload history missing");
				const auto* entry=ObjTypeOpt(obj_history,global::_app->history.Value(0).ToInt());
				check(entry&&entry->script==ID_action_res_block_settings&&entry->save_res_edit==resSave,"native ownership wrong reload history");
			};
			check(relations("before")&&createBlocked("before"),"native fresh scenery ownership invalid before save");
			update();draw("warm");const auto referenceImage=draw("reference");
			check(draw("reference-repeat")==referenceImage,"native ownership reference render unstable");
			action_tl_hide(scope,lookup(rootSave)->id);check(draw("hidden")!=referenceImage,"native ownership visible scenery positive failed");
			action_tl_hide(scope,lookup(rootSave)->id);check(draw("restored")==referenceImage,"native ownership visibility restore changed");
			history_clear(scope);update();
			const auto state=snapshot(true),geometry=meshSnapshot();check(project_save(scope),"native ownership baseline save failed");
			const auto baseline=read(project);
			check(persisted(baseline,"before"),"native initial ownership not serialized");
			check(project_load(scope,StringType(project),true),"native first ownership reopen failed");update();draw("first-warm");
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("first-reference")==referenceImage&&read(source)==sourceBytes,
				"native first ownership reopen unrelated scene changed");
			const bool firstOwners=relations("first");
			check(project_save(scope),"native first ownership resave failed");
			const auto canonical=read(project);
			const bool firstPersisted=persisted(canonical,"first"),firstSemantic=document(baseline)==document(canonical);
			std::fprintf(stderr,"SCENERY_PART_ROOT_CANONICAL first_semantic=%d first_bytes=%d\n",int(firstSemantic),int(baseline==canonical));
			reload();
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("reloaded")==referenceImage&&read(source)==sourceBytes,
				"native subsequent scenery rebind altered unrelated scene");
			const bool reloadOwners=relations("reload");
			const VarType entry=global::_app->history.Value(0);
			action_toolbar_undo(scope);check(global::_app->history_pos==1&&global::_app->history.Value(0)==entry&&snapshot(true)==state&&meshSnapshot()==geometry,
				"native ownership reload undo changed unrelated state");
			action_toolbar_redo(scope);check(global::_app->history_pos==0&&global::_app->history.Value(0)==entry&&snapshot(true)==state&&meshSnapshot()==geometry,
				"native ownership reload redo changed unrelated state");
			check(project_save(scope),"native ownership post-reload save failed");
			const auto reloaded=read(project);
			const bool reloadPersisted=persisted(reloaded,"reload"),reloadSemantic=document(canonical)==document(reloaded);
			check(project_load(scope,StringType(project),true),"native second ownership reopen failed");update();draw("second-warm");
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("second-reference")==referenceImage&&read(source)==sourceBytes,
				"native second ownership reopen unrelated scene changed");
			const bool secondOwners=relations("second");
			check(project_save(scope),"native second ownership save failed");
			const auto second=read(project);
			const bool secondPersisted=persisted(second,"second"),secondSemantic=document(canonical)==document(second);
			const bool secondBytes=canonical==reloaded&&canonical==second;
			write(directory.filePath("before-project.json"),baseline);write(directory.filePath("canonical-project.json"),canonical);
			write(directory.filePath("reload-project.json"),reloaded);write(directory.filePath("second-project.json"),second);
			std::fprintf(stderr,"SCENERY_PART_ROOT_CANONICAL reload_semantic=%d second_semantic=%d second_bytes=%d\n",
				int(reloadSemantic),int(secondSemantic),int(secondBytes));std::fflush(stderr);
			tl_deselect_all();tl_select(ScopeAny(lookup(modelPartSave)->id));app_update_tl_edit(scope);
			check(global::tl_edit==lookup(modelPartSave)->id,"native model part selection did not resolve stable row");
			const auto* selectedOwner=ObjTypeOpt(obj_timeline,lookup(modelPartSave)->part_root.ToInt());
			const bool selectedCorrect=selectedOwner&&selectedOwner->id==lookup(rootSave)->id&&selectedOwner->type==e_tl_type_SCENERY;
			std::fprintf(stderr,"SCENERY_PART_ROOT_SELECTION owner=%d\n",int(selectedCorrect));std::fflush(stderr);
			const bool secondBlocked=createBlocked("second");
			std::fprintf(stderr,"SCENERY_PART_ROOT_RESULT first=%d/%d reload=%d/%d second=%d/%d semantic=%d/%d/%d blocked=%d second_bytes=%d\n",
				int(firstOwners),int(firstPersisted),int(reloadOwners),int(reloadPersisted),int(secondOwners),int(secondPersisted),
				int(firstSemantic),int(reloadSemantic),int(secondSemantic),int(secondBlocked),int(secondBytes));std::fflush(stderr);
			check(firstOwners&&firstPersisted&&reloadOwners&&reloadPersisted&&secondOwners&&secondPersisted&&
				firstSemantic&&reloadSemantic&&secondSemantic&&secondBytes&&selectedCorrect&&secondBlocked,"native scenery part_root ownership did not roundtrip");
			project_reset(scope);
		}
		std::fprintf(stderr,"native scenery part_root ownership selection history and repeated reopen passed\n");std::fflush(stderr);
	}

		static bool RunNativeSceneryPartRootTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SCENERY_PART_ROOT_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native scenery part_root startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeSceneryPartRoot(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native scenery part_root failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native scenery part_root failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}

	extern bool SceneryRebindLookupControl(IntType list,VarType res,const QVector<VarType>& parts,bool expectIndex,QVector<IntType>& trace);

	static void CheckNativeSceneryRebind(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QVector<QString> palette;
		QVector<VarType> tltypes;
		for(const QString& name:{QString("minecraft:chest[facing=north,type=single,waterlogged=false]"),
			QString("minecraft:trapped_chest[facing=north,type=single,waterlogged=false]"),
			QString("minecraft:ender_chest[facing=north,waterlogged=false]"),
			QString("minecraft:oak_trapdoor[facing=north,half=bottom,open=false,powered=false,waterlogged=false]"),
			QString("minecraft:barrel[facing=north,open=false]"),
			QString("minecraft:lever[face=floor,facing=north,powered=false]"),
			QString("minecraft:oak_fence_gate[facing=north,in_wall=false,open=false,powered=false]")})
		{
			const ArrType parsed=builder_read_block_state(StringType(name));
			const auto* block=ObjTypeOpt(obj_block,parsed.Value(0).ToInt());
			if(!block||!(block->timeline>0)||block->tl_type==STR(0)||tltypes.contains(block->tl_type))continue;
			palette.append(name);tltypes.append(block->tl_type);
			if(palette.size()==2)break;
		}
		check(palette.size()==2,"native animated scenery block palette missing two genuine extraction types");
		std::fprintf(stderr,"SCENERY_REBIND_PALETTE %s %s\n",qPrintable(palette[0]),qPrintable(palette[1]));
		for(int fixture:{8,128,256,1024,2048,-1})
		{
			project_reset(scope);
			const int count=fixture<0?0:fixture;
			const int width=count<=8?16:64,length=count?((count+(width/2)-1)/(width/2))*2:16;
			QTemporaryDir directory(QDir::tempPath()+QString("/scenery-rebind-%1-XXXXXX").arg(fixture));
			check(directory.isValid(),"native scenery rebind directory missing");
			if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_SCENERY_REBIND")==1)directory.setAutoRemove(false);
			const QString project=directory.filePath("scenery.miproject"),source=directory.filePath("fixture.schem");
			global::_app->project_folder=StringType(directory.path());global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("scenery rebind");
			QByteArray nbt,data;
			for(int y=0;y<2;++y)for(int z=0;z<length;++z)for(int x=0;x<width;++x)
			{
				int p=0;
				if(y==0)p=1;
				else if(!(x%2)&&!(z%2))
				{
					const int n=x/2+(z/2)*(width/2);
					if(n<count)p=n%8==0?3:2;
				}
				data.append(char(p));
			}
			QDataStream out(&nbt,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](quint8 type,const QByteArray& value){out<<type;name(value);};
			tag(10,"Schematic");tag(2,"Width");out<<qint16(width);tag(2,"Length");out<<qint16(length);tag(2,"Height");out<<qint16(2);
			tag(3,"Version");out<<qint32(2);tag(3,"DataVersion");out<<qint32(3700);tag(3,"PaletteMax");out<<qint32(4);
			tag(10,"Palette");tag(3,"minecraft:air");out<<qint32(0);tag(3,"minecraft:stone");out<<qint32(1);
			tag(3,palette[0].toUtf8());out<<qint32(2);tag(3,palette[1].toUtf8());out<<qint32(3);out<<quint8(0);
			tag(7,"BlockData");out<<qint32(data.size());check(out.writeRawData(data.constData(),data.size())==data.size(),"native scenery NBT write failed");
			tag(11,"Offset");out<<qint32(3)<<qint32(0)<<qint32(0)<<qint32(0);
			tag(10,"Metadata");out<<quint8(0);tag(9,"BlockEntities");out<<quint8(10)<<qint32(0);
			tag(9,"Entities");out<<quint8(10)<<qint32(0);out<<quint8(0);
			check(out.status()==QDataStream::Ok&&Gzip::Compress(nbt,source)&&QFileInfo(source).size()<50*1024,
				"native compact scenery rebind source generation failed");
			auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native scenery file read failed");return f.readAll();};
			auto write=[&](const QString& path,const QByteArray& bytes){QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native scenery file write failed");};
			auto document=[&](const QByteArray& bytes){
				QJsonParseError error;const auto parsed=QJsonDocument::fromJson(bytes,&error);
				check(error.error==QJsonParseError::NoError&&parsed.isObject(),"native scenery project JSON invalid");return parsed.object();
			};
			const QByteArray sourceBytes=read(source);
			auto* res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));
			check(res,"native scenery resource missing");const VarType resSave=res->save_id;
			res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;
			res_load(ScopeAny(res->id));project_reset_loaded(scope);
			check(res->ready&&res->block_meshes.Size()>0,"native scenery resource not loaded");
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native scenery bench missing");
			const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,
				replace=global::_app->setting_scenery_replace_ground;
			const auto before=Object::GetAll(ID_obj_timeline);
			bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;
			global::_app->setting_scenery_replace_ground=false;action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
			obj_timeline* root=nullptr;
			for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
				if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
			check(root,"native scenery root missing");
			const VarType rootSave=root->save_id;
			auto lookup=[&](const VarType& save){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(save).ToInt());check(row,"native scenery stable row missing");return row;
			};
			auto resource=[&]{
				auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native scenery resource not ready");return row;
			};
			auto rootCount=[&]{const auto* row=lookup(rootSave);return ds_list_valid(row->part_list)?ds_list_size(row->part_list):IntType(0);};
			auto srcCount=[&]{const auto* row=resource();return ds_list_valid(row->scenery_tl_list)?ds_list_size(row->scenery_tl_list):IntType(0);};
			check(rootCount()==count&&srcCount()==count,QString("native ordinary animated scenery extraction expected=%1 root=%2 source=%3").arg(count).arg(rootCount()).arg(srcCount()));
			auto partAt=[&](IntType p){
				auto* row=ObjTypeOpt(obj_timeline,DsList(lookup(rootSave)->part_list).Value(p).ToInt());
				check(row&&row->part_of==lookup(rootSave)->id,"native scenery part binding missing");return row;
			};
			QVector<VarType> oldIds;
			for(IntType i=0;i<rootCount();++i)oldIds.append(partAt(i)->save_id);
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));check(camera,"native scenery camera missing");
			const VarType cameraSave=camera->save_id;
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			field(camera,e_value_POS_X,width*8.0);field(camera,e_value_POS_Y,-std::max(width,length)*24.0);
			field(camera,e_value_POS_Z,18);field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);
			field(camera,e_value_CAM_FOV,45);global::_app->project_render_distance=4096;
			VarType keeperSave=null_,attachmentSave=null_;
			if(count>0)
			{
				RealType sy=resource()->scenery_size.Value(Y_).ToReal()*block_size_;
				for(IntType p=0;p<rootCount()&&keeperSave==null_;++p)
				{
					auto* row=partAt(p);
					for(IntType i=0;i<srcCount();++i)
					{
						auto* src=ObjTypeOpt(obj_block_tl,DsList(resource()->scenery_tl_list).Value(i).ToInt());
						const auto* block=src?ObjTypeOpt(obj_block,src->block.ToInt()):nullptr;
						if(!block||block->tl_type!=tltypes[0])continue;
						if(std::abs(row->value_default.ValueRef(e_value_POS_X).ToReal()-src->position.Value(Y_).ToReal())<.01&&
							std::abs(row->value_default.ValueRef(e_value_POS_Y).ToReal()-(sy-src->position.Value(X_).ToReal()))<.01&&
							std::abs(row->value_default.ValueRef(e_value_POS_Z).ToReal()-src->position.Value(Z_).ToReal())<.01)
						{keeperSave=row->save_id;break;}
					}
				}
				check(keeperSave!=null_,"native retained animated scenery row missing");
				auto* keeper=lookup(keeperSave);
				auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(keeper->id),IntType(4)));
				check(key,"native scenery authored key missing");
				key->value[e_value_POS_X]=keeper->value_default.ValueRef(e_value_POS_X).ToReal()+1;
				auto* attachment=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_FOLDER));
				check(attachment,"native scenery authored attachment missing");
				attachment->name=StringType("authored attachment");tl_set_parent(ScopeAny(attachment->id),keeper->id);attachmentSave=attachment->save_id;
			}
			auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();
				for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
				tl_update_matrix(scope);};
			auto snapshot=[&](bool stable){
				QByteArray bytes;QDataStream stream(&bytes,QIODevice::WriteOnly);
				auto identity=[&](obj_timeline* row){
					if(stable)stream<<row->save_id.ToStr().QStr();
					stream<<row->name.ToStr().QStr()<<qint64(row->type.ToInt())<<row->block_name.ToStr().QStr()<<row->model_name.ToStr().QStr();
					for(IntType v=e_value_POS_X;v<=e_value_POS_Z;++v)stream<<double(row->value_default.ValueRef(v).ToReal());
					for(int v=0;v<16;++v)stream<<double(row->matrix_render.Real(v));
					for(int v=0;v<3;++v)stream<<double(row->world_pos.Value(v).ToReal());
					stream<<qint64(ds_list_size(row->keyframe_list));
					for(IntType i=0;i<ds_list_size(row->keyframe_list);++i)
					{
						const auto* k=ObjTypeOpt(obj_keyframe,DsList(row->keyframe_list).Value(i).ToInt());
						check(k,"native scenery key missing");
						stream<<double(k->position)<<double(k->value.Value(e_value_POS_X).ToReal());
					}
				};
				std::function<void(obj_timeline*)> tree=[&](obj_timeline* row){
					identity(row);stream<<qint64(ds_list_size(row->tree_list));
					for(IntType c=0;c<ds_list_size(row->tree_list);++c)
					{
						auto* child=ObjTypeOpt(obj_timeline,DsList(row->tree_list).Value(c).ToInt());
						check(child&&child->parent==row->id,"native scenery child tree changed");tree(child);
					}
				};
				stream<<qint64(rootCount());
				for(IntType p=0;p<rootCount();++p)tree(partAt(p));
				return bytes;
			};
			auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");
				global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
				global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;
				global::render_watermark=false;global::render_hidden=false;app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,lookup(cameraSave)->id,StringType("image"),320,180);render_high(scope);
				const IntType rendered=render_done();const QString png=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(png)),"native scenery frame save failed");surface_free(rendered);
				QImage image(png);check(image.size()==QSize(320,180),"native scenery render dimensions wrong");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			update();draw("warm");const auto referenceImage=draw("reference");
			check(draw("reference-repeat")==referenceImage,"native scenery repeated reference unstable");
			if(count==256)
			{
				action_tl_hide(scope,lookup(rootSave)->id);
				const auto hidden=draw("hidden");check(hidden!=referenceImage,"native scenery render positive control failed");
				action_tl_hide(scope,lookup(rootSave)->id);
				check(draw("restored")==referenceImage,"native scenery visibility restoration changed");
				auto* probe=partAt(0);auto* miss=partAt(1);auto* boundary=partAt(2);
				const ArrType orig0=probe->value_default,orig1=miss->value_default,orig2=boundary->value_default;
				auto pos=[&](obj_timeline* row,RealType x,RealType y,RealType z){
					row->value_default[e_value_POS_X]=x;row->value_default[e_value_POS_Y]=y;row->value_default[e_value_POS_Z]=z;
				};
				pos(probe,-.001,4.999,-1.001);pos(miss,100000,100000,100000);pos(boundary,0,32,32);
				const RealType height=resource()->scenery_size.Value(Y_).ToReal()*block_size_;
				const IntType list=ds_list_create();
				QVector<IntType> created;
				auto add=[&](RealType x,RealType y,RealType z,bool match){
					auto* row=new obj_block_tl;created.append(row->id);
					row->position=vec3(height-y,x,z);
					row->model_name=probe->type==e_tl_type_BLOCK?(match?VarType(STR(0)):VarType(StringType("other-model"))):
						(match?probe->model_name:VarType(StringType("other-model")));
					row->block=DsMap(static_cast<obj_minecraft_assets*>(Obj(global::mc_assets))->block_name_map).Value(probe->block_name);
					ds_list_add({list,row->id});return row;
				};
				add(-.012,5.008,-.992,true);add(.010,5.008,-.992,true);
				add(.008,5.008,-.992,false);auto* good=add(.008,5.008,-.992,true);ds_list_add({list,good->id});
				add(.01,32,32,true);add(std::nextafter(.01,0.0),32,32,true);
				auto* distant=add(9000,9000,9000,true);
				while(ds_list_size(list)<256)ds_list_add({list,distant->id});
				QVector<VarType> queries;
				for(int n=0;n<32;++n)queries.append(miss->id);
				for(int n=0;n<4;++n)queries.append(probe->id);
				queries.append(boundary->id);
				while(queries.size()<256)queries.append(miss->id);
				QVector<IntType> trace;
				check(SceneryRebindLookupControl(list,resource()->id,queries,true,trace)&&
					trace[31]==-1&&trace[32]==3&&trace[33]==4&&trace[34]==2&&trace[35]==-1&&trace[36]==6,
					"native spatial first exact/name, fallback, duplicate or .01 boundary changed");
				const VarType saved=distant->position;
				distant->position=vec3(0,RealType(1099511627777.0),0);
				check(SceneryRebindLookupControl(list,resource()->id,queries,false,trace),"native oversized source fallback changed");
				distant->position=vec3(0,std::numeric_limits<RealType>::quiet_NaN(),0);
				check(SceneryRebindLookupControl(list,resource()->id,queries,false,trace),"native nonfinite source fallback changed");
				distant->position=saved;
				ArrType referenced=ArrType::From({saved.Value(X_),saved.Value(Y_),saved.Value(Z_)});
				distant->position.SetUndefined();distant->position.SetVar(VarType::CreateRef(referenced),false);
				check(SceneryRebindLookupControl(list,resource()->id,queries,false,trace),"native referenced source fallback changed");
				distant->position.SetUndefined();distant->position=saved;
				probe->value_default[e_value_POS_X]=std::numeric_limits<RealType>::quiet_NaN();
				check(SceneryRebindLookupControl(list,resource()->id,queries,true,trace),"native malformed individual old query fallback changed");
				probe->value_default=orig0;miss->value_default=orig1;boundary->value_default=orig2;
				ds_list_destroy(list);for(IntType id:created)instance_destroy(ScopeAny(id));
				std::fprintf(stderr,"SCENERY_REBIND_CONTROL ordered exact fallback duplicate negative fractional boundary malformed exact\n");
			}
			history_clear(scope);tl_deselect_all();update();
			const auto state=snapshot(true),geometry=meshSnapshot();check(project_save(scope),"native scenery baseline save failed");
			const auto initial=read(project);
			write(directory.filePath("initial-project.json"),initial);
			check(project_load(scope,StringType(project),true),"native initial scenery reopen failed");update();draw("canonical-warm");
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("canonical-reference")==referenceImage&&read(source)==sourceBytes&&project_save(scope),
				"native initial scenery reopen changed state, geometry or pixels");
			const auto baseline=read(project);
			write(directory.filePath("canonical-project.json"),baseline);
			check(document(initial)==document(baseline),"native initial scenery reopen changed full project JSON");
			check(project_load(scope,StringType(project),true),"native canonical scenery reopen failed");update();draw("canonical-second-warm");
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("canonical-second-reference")==referenceImage&&read(source)==sourceBytes&&project_save(scope)&&read(project)==baseline,
				"native canonical scenery second reopen changed project bytes, state, geometry or pixels");
			std::fprintf(stderr,"SCENERY_REBIND_CANONICAL fixture=%d full_json=1 second_bytes=1\n",fixture);
			auto reload=[&](bool reduce){
				auto* r=resource();global::res_edit=r->id;
				action_res_block_settings(scope,reduce?VarType(false):r->scenery_tl_all_types,
					reduce?ArrType::From({tltypes[0]}):r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,
					r->scenery_filter_enabled,r->scenery_filter_mode,array_copy_1d(r->scenery_filter_array));
				check(resource()==r&&!load_active(),"native compact scenery whole reload was asynchronous or resource identity changed");
				check(global::_app->history_pos==0&&global::_app->history_amount==1,"native scenery reload history cursor wrong");
				const auto* entry=ObjTypeOpt(obj_history,global::_app->history.Value(0).ToInt());
				check(entry&&entry->script==ID_action_res_block_settings&&entry->save_res_edit==resSave,
					"native scenery incorrect reload history");
			};
			for(int trial=0;trial<2;++trial)
			{
				history_clear(scope);reload(false);
				check(srcCount()==count&&rootCount()==count&&snapshot(true)==state&&meshSnapshot()==geometry,
					"native unchanged scenery reload changed IDs/geometry state");
				check(draw(QString("trial-%1").arg(trial))==referenceImage,"native scenery reload rendered pixels changed");
				const VarType entry=global::_app->history.Value(0);
				action_toolbar_undo(scope);check(global::_app->history_pos==1&&global::_app->history.Value(0)==entry&&snapshot(true)==state&&meshSnapshot()==geometry,
					"native unchanged scenery undo state changed");
				action_toolbar_redo(scope);check(global::_app->history_pos==0&&global::_app->history.Value(0)==entry&&snapshot(true)==state&&meshSnapshot()==geometry,
					"native unchanged scenery redo state changed");
				check(project_save(scope)&&read(project)==baseline&&read(source)==sourceBytes,
					"native unchanged scenery reload changed authored files");
			}
			check(project_load(scope,StringType(project),true),"native unchanged scenery reopen failed");update();draw("reopen-warm");
			check(snapshot(true)==state&&meshSnapshot()==geometry&&draw("reopen-reference")==referenceImage&&project_save(scope)&&read(project)==baseline&&read(source)==sourceBytes,
				"native unchanged scenery reopen changed state, geometry or pixels");
			std::fprintf(stderr,"SCENERY_REBIND_CLEAN fixture=%d exact history geometry render reopen\n",fixture);
			if(count==1024)
			{
				QByteArray changedReference,changedMesh,undoReference,redoReference;QImage changedImage;
				for(int mode:{0,1})
				{
					write(project,baseline);check(project_load(scope,StringType(project),true),"native scenery baseline reopen failed");update();
					check(snapshot(true)==state,"native reopened unchanged scenery state changed");
					history_clear(scope);reload(true);
					const int remaining=count-count/8;
					check(rootCount()==remaining&&srcCount()==remaining&&
						lookup(attachmentSave)->parent==lookup(keeperSave)->id&&ds_list_size(lookup(keeperSave)->keyframe_list)==1,
						"native reduced extraction discarded retained authored state");
					int retained=0;
					for(const auto& id:oldIds)if(save_id_find(id)!=null_)++retained;
					check(retained==remaining,"native reduced extraction stable IDs lost");
					const auto changed=snapshot(false),currentMesh=meshSnapshot();const auto image=draw(QString("changed-%1").arg(mode));
					if(mode==0){changedReference=changed;changedMesh=currentMesh;changedImage=image;}
					else check(changed==changedReference&&currentMesh==changedMesh&&image==changedImage,"native reduced extraction A/B differs");
					action_toolbar_undo(scope);
					check(global::_app->history_pos==1&&rootCount()==count&&srcCount()==count&&
						lookup(attachmentSave)->parent==lookup(keeperSave)->id,"native reduced scenery undo failed");
					const auto undone=snapshot(false);if(mode==0)undoReference=undone;else check(undone==undoReference,"native scenery undo differs");
					action_toolbar_redo(scope);
					check(global::_app->history_pos==0&&rootCount()==remaining&&lookup(attachmentSave)->parent==lookup(keeperSave)->id,
						"native reduced scenery redo failed");
					const auto redone=snapshot(false),redoMesh=meshSnapshot();if(mode==0)redoReference=redone;else check(redone==redoReference,"native scenery redo differs");
					const auto persisted=draw(QString("persisted-%1").arg(mode));
					const auto stableRedone=snapshot(true);
					check(project_save(scope),"native changed scenery save failed");const auto bytes=read(project);
					write(directory.filePath(QString("changed-initial-%1.json").arg(mode)),bytes);
					check(project_load(scope,StringType(project),true),"native changed scenery reopen failed");update();draw(QString("changed-warm-%1").arg(mode));
					check(snapshot(true)==stableRedone&&meshSnapshot()==redoMesh&&draw(QString("changed-reopen-%1").arg(mode))==persisted&&project_save(scope)&&read(source)==sourceBytes,
						"native changed scenery persisted state or pixels changed");
					const auto canonical=read(project);
					write(directory.filePath(QString("changed-canonical-%1.json").arg(mode)),canonical);
					check(document(bytes)==document(canonical),"native changed scenery first reopen changed full project JSON");
					check(project_load(scope,StringType(project),true),"native changed scenery second reopen failed");update();draw(QString("changed-second-warm-%1").arg(mode));
					check(snapshot(true)==stableRedone&&meshSnapshot()==redoMesh&&draw(QString("changed-second-reopen-%1").arg(mode))==persisted&&project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,
						"native changed scenery second reopen changed canonical bytes, state, geometry or pixels");
					std::fprintf(stderr,"SCENERY_REBIND_CHANGED_CANONICAL mode=%d full_json=1 second_bytes=1\n",mode);
				}
				std::fprintf(stderr,"SCENERY_REBIND_CHANGED retained key attachment IDs reduced extraction undo redo render reopen exact\n");
			}
			project_reset(scope);
		}
		std::fprintf(stderr,"native scenery rebind exact ordering geometry history render and reopen passed\n");std::fflush(stderr);
	}

	static bool RunNativeSceneryRebindTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SCENERY_REBIND_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native scenery rebind startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeSceneryRebind(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native scenery rebind failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native scenery rebind failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}

	static void CheckNativeLitematicEntityOrigin(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		const int width=16,height=26,length=16;
		const QVector<int> masks{-1,0,1,2,4,7};
		QByteArray referenceState,referenceGeometry;
		QVector<QImage> referenceImages;
		bool allExact=true;
		for(int mask:masks)
		{
			project_reset(scope);
			QTemporaryDir directory(QDir::tempPath()+QString("/litematic-entity-origin-%1-XXXXXX").arg(mask));
			check(directory.isValid(),"native litematic directory missing");
			if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_LITEMATIC_ENTITY_ORIGIN")==1)directory.setAutoRemove(false);
			const bool sponge=mask<0;
			const QString source=directory.filePath(sponge?"fixture.schem":"fixture.litematic"),project=directory.filePath("fixture.miproject");
			global::_app->project_folder=StringType(directory.path());global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("litematic entity origin");
			QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& v){out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
			auto tag=[&](quint8 t,const QByteArray& n){out<<t;name(n);};
			auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
			auto string=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
			auto vec=[&](const QByteArray& n,int x,int y,int z){tag(10,n);integer("x",x);integer("y",y);integer("z",z);out<<quint8(0);};
			const int signedMask=sponge?0:mask;
			const int sx=(signedMask&1)?width-1:0,sy=(signedMask&2)?height-1:0,sz=(signedMask&4)?length-1:0;
			const int cells=width*height*length;
			auto entity=[&](double x,double y,double z){
				if(sponge)string("Id","minecraft:painting");
				tag(9,"Pos");out<<quint8(6)<<qint32(3)<<double(x-sx)<<double(y-sy)<<double(z-sz);
				if(sponge)tag(10,"Data");
				string("id","minecraft:painting");string("variant","minecraft:kebab");tag(1,"Facing");out<<qint8(0);
				integer("TileX",int(std::floor(x))-sx);integer("TileY",int(std::floor(y))-sy);integer("TileZ",int(std::floor(z))-sz);
				if(sponge)out<<quint8(0);
				out<<quint8(0);
			};
			if(sponge)
			{
				tag(10,"");tag(10,"Schematic");integer("Version",3);integer("DataVersion",3700);
				tag(2,"Width");out<<qint16(width);tag(2,"Height");out<<qint16(height);tag(2,"Length");out<<qint16(length);
				tag(11,"Offset");out<<qint32(3)<<qint32(0)<<qint32(0)<<qint32(0);
				tag(10,"Blocks");tag(10,"Palette");integer("minecraft:air",0);integer("minecraft:stone",1);out<<quint8(0);
				const QByteArray blocks=QByteArray(width*length,char(1))+QByteArray(cells-width*length,char(0));
				tag(7,"Data");out<<qint32(blocks.size());check(out.writeRawData(blocks.constData(),blocks.size())==blocks.size(),"native Sponge block data write failed");
				tag(9,"BlockEntities");out<<quint8(10)<<qint32(0);out<<quint8(0);
				tag(9,"Entities");out<<quint8(10)<<qint32(2);entity(11.5,16.5,10.5);entity(15.5,25.5,15.5);
				out<<quint8(0)<<quint8(0);
			}
			else
			{
				tag(10,"");integer("Version",6);integer("MinecraftDataVersion",3700);
				tag(10,"Metadata");string("Name","native entity origin");integer("RegionCount",1);
				vec("EnclosingSize",width,height,length);out<<quint8(0);
				tag(10,"Regions");tag(10,"test");
				vec("Position",-13+sx,4+sy,27+sz);
				vec("Size",(signedMask&1)?-width:width,(signedMask&2)?-height:height,(signedMask&4)?-length:length);
				tag(9,"BlockStatePalette");out<<quint8(10)<<qint32(2);
				string("Name","minecraft:air");out<<quint8(0);string("Name","minecraft:stone");out<<quint8(0);
				QVector<quint64> packed((cells*2+63)/64,0);
				for(int y=0;y<height;++y)for(int z=0;z<length;++z)for(int x=0;x<width;++x)
				{
					const int p=x+z*width+y*width*length;
					if(y==0)packed[p/32]|=quint64(1)<<(2*(p%32));
				}
				tag(12,"BlockStates");out<<qint32(packed.size());for(quint64 word:packed)out<<word;
				tag(9,"TileEntities");out<<quint8(10)<<qint32(0);
				tag(9,"Entities");out<<quint8(10)<<qint32(2);entity(11.5,16.5,10.5);entity(15.5,25.5,15.5);
				out<<quint8(0)<<quint8(0)<<quint8(0);
			}
			check(out.status()==QDataStream::Ok&&Gzip::Compress(bytes,source)&&QFileInfo(source).size()<50*1024,"native litematic source creation failed");
			auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native litematic file read failed");return f.readAll();};
			auto write=[&](const QString& path,const QByteArray& data){QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(data)==data.size(),"native litematic evidence write failed");};
			auto document=[&](const QByteArray& data){QJsonParseError e;const auto d=QJsonDocument::fromJson(data,&e);check(e.error==QJsonParseError::NoError&&d.isObject(),"native litematic project JSON invalid");return d.object();};
			const QByteArray sourceBytes=read(source);
			auto* res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));
			check(res,"native litematic resource missing");const VarType resSave=res->save_id;
			res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;
			res_load(ScopeAny(res->id));project_reset_loaded(scope);
			check(res->ready&&res->block_meshes.Size()>0,"native litematic resource not loaded");
			check(res->scenery_size.Value(X_)==width&&res->scenery_size.Value(Y_)==length&&res->scenery_size.Value(Z_)==height,"native litematic region size changed");
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);check(bench,"native litematic bench missing");
			const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,replace=global::_app->setting_scenery_replace_ground;
			const auto before=Object::GetAll(ID_obj_timeline);
			bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
			obj_timeline* root=nullptr;
			for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
				if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
			check(root,"native litematic root missing");const VarType rootSave=root->save_id;
			auto lookup=[&](const VarType& save){auto* row=ObjTypeOpt(obj_timeline,save_id_find(save).ToInt());check(row,"native litematic stable timeline missing");return row;};
			auto resource=[&]{auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native litematic resource not ready");return row;};
			auto paintings=[&]{
				QVector<obj_timeline*> rows;const auto* owner=lookup(rootSave);
				for(IntType i=0;i<ds_list_size(owner->part_list);++i)
				{
					auto* row=ObjTypeOpt(obj_timeline,DsList(owner->part_list).Value(i).ToInt());
					check(row&&row->part_of==owner->id&&row->parent==owner->id&&row->part_root==owner->id&&row->type==e_tl_type_SPECIAL_BLOCK&&row->model_name==StringType("painting"),
						"native litematic painting type or owner changed");
					check(state_vars_get_value(row->model_state,StringType("variant"))==StringType("painting_kebab")&&ds_list_size(row->part_list)==1,"native litematic painting model state missing");
					auto* part=ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(0).ToInt());
					check(part&&part->type==e_tl_type_MODEL_PART&&part->parent==row->id&&part->part_of==row->id&&part->part_root==owner->id,"native painting actual model part missing");
					rows.append(row);
				}
				std::sort(rows.begin(),rows.end(),[](const auto* a,const auto* b){return a->value_default.ValueRef(e_value_POS_Z).ToReal()<b->value_default.ValueRef(e_value_POS_Z).ToReal();});
				return rows;
			};
			
			global::_app->project_render_distance=4096;
			auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;tl_update_matrix(scope);app_update_animate(scope,false,null_,true);};
			auto state=[&](bool stable){
				QByteArray data;QDataStream stream(&data,QIODevice::WriteOnly);const auto rows=paintings();stream<<qint64(rows.size());
				for(auto* row:rows)
				{
					auto* child=ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(0).ToInt());
					for(auto* p:{row,child})
					{
						if(stable)stream<<p->save_id.ToStr().QStr();
						stream<<p->name.ToStr().QStr()<<p->model_name.ToStr().QStr()<<qint64(p->type.ToInt());
						for(IntType v=e_value_POS_X;v<=e_value_POS_Z;++v)stream<<double(p->value_default.ValueRef(v).ToReal());
						for(int v=0;v<16;++v)stream<<double(p->matrix_render.Real(v));
					}
				}
				return data;
			};
			auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
				QVector<QImage> images;
				const VarType oldFrom=global::_app->cam_work_from,oldXY=global::_app->cam_work_angle_look_xy,oldZ=global::_app->cam_work_angle_look_z,
					oldRoll=global::_app->cam_work_roll,oldFov=global::_app->setting_work_camera_fov;
				const VecType center=point3D_mul_matrix(point3D(208,40,328),lookup(rootSave)->matrix);
				const QVector<VecType> directions{VecType(0,1,0),VecType(0,-1,0),VecType(1,0,0),VecType(-1,0,0)};
				for(int view=0;view<directions.size();++view)
				{
					VecType dir=directions[view],from=center-dir*400;
					int angle=-1;for(int test:{0,90,180,270})
						if(std::abs(lengthdir_x(1.0,test+180)-dir.Real(X_))<.001&&std::abs(lengthdir_y(1.0,test+180)-dir.Real(Y_))<.001)angle=test;
					check(angle>=0,"native cardinal work camera direction missing");
					global::_app->cam_work_from=point3D(from.Real(X_),from.Real(Y_),from.Real(Z_));
					global::_app->cam_work_angle_look_xy=angle;global::_app->cam_work_angle_look_z=0;global::_app->cam_work_roll=0;global::_app->setting_work_camera_fov=45;
					const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;const IntType oldView=global::render_view_current;
					global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");global::render_view_current=null_;
					global::renderer_current=e_renderer_STANDARD;global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;
					global::render_watermark=false;global::render_hidden=false;app_update_cameras(e_renderer_STANDARD,false);
					const IntType surf=surface_require(null_,320,180);render_start(scope,surf,null_,StringType("image"),320,180);
					const VecType actualFrom=point3D(global::cam_from.Value(X_),global::cam_from.Value(Y_),global::cam_from.Value(Z_));
					const VecType actualTo=point3D(global::cam_to.Value(X_),global::cam_to.Value(Y_),global::cam_to.Value(Z_));
					check((actualFrom-from).GetLength()<.001&&(actualTo-actualFrom-dir).GetLength()<.001,"native actual work camera origin/direction mismatch");
					render_high(scope);const IntType rendered=render_done();
					const QString png=directory.filePath(QString("%1-%2.png").arg(label).arg(view));check(surface_save(rendered,StringType(png)),"native litematic render save failed");surface_free(rendered);
					QImage image(png);check(image.size()==QSize(320,180),"native litematic render size wrong");images.append(image.convertToFormat(QImage::Format_RGBA8888));
					global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				}
				global::_app->cam_work_from=oldFrom;global::_app->cam_work_angle_look_xy=oldXY;global::_app->cam_work_angle_look_z=oldZ;global::_app->cam_work_roll=oldRoll;global::_app->setting_work_camera_fov=oldFov;
				return images;
			};
			update();auto rows=paintings();const int count=rows.size();const auto geom=meshSnapshot(),liveState=state(false);
			auto* loaded=resource();
			const int sourceCount=ds_list_valid(loaded->scenery_tl_list)?int(ds_list_size(loaded->scenery_tl_list)):0;
			std::fprintf(stderr,"LITEMATIC_ENTITY_INVENTORY mask=%d source=%d timelines=%d\n",mask,sourceCount,count);
			for(auto* row:rows)
			{
				auto* child=ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(0).ToInt());
				std::fprintf(stderr,"LITEMATIC_ENTITY_POSITION mask=%d id=%s local=%.6f,%.6f,%.6f world=%.6f,%.6f,%.6f rotation=%.6f hide=%d child_hide=%d\n",
					mask,qPrintable(row->save_id.ToStr().QStr()),row->value_default.Value(e_value_POS_X).ToReal(),row->value_default.Value(e_value_POS_Y).ToReal(),
					row->value_default.Value(e_value_POS_Z).ToReal(),row->world_pos.Value(X_).ToReal(),row->world_pos.Value(Y_).ToReal(),row->world_pos.Value(Z_).ToReal(),
					row->value_default.Value(e_value_ROT_Z).ToReal(),int(row->hide>0),int(child->hide>0));
			}
			std::fflush(stderr);
			check(sourceCount==count,"native source/timeline painting inventory differs");
			{
				check(count==2,"native painting inventory does not match fixture");
				for(int n=0;n<2;++n)
				{
					const auto* row=rows[n];
					const double x=n?247.5:167.5,y=n?8:72,z=n?400:256;
					check(std::abs(row->value_default.Value(e_value_POS_X).ToReal()-x)<.01&&std::abs(row->value_default.Value(e_value_POS_Y).ToReal()-y)<.01&&
						std::abs(row->value_default.Value(e_value_POS_Z).ToReal()-z)<.01&&row->value_default.Value(e_value_ROT_Z)==90,
						"native painting local transform not authoritative");
				}
			}
			draw("warm");const auto images=draw("reference");
			check(draw("reference-repeat")==images,"native litematic repeated render unstable");
			for(auto* row:rows)action_tl_hide(scope,row->id);
			update();
			for(auto* row:rows)check(row->hide>0&&ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(0).ToInt())->hide>0,"native painting hide did not reach model part");
			const auto hidden=draw("hidden");
			for(auto* row:rows)action_tl_hide(scope,row->id);
			update();
			for(auto* row:rows)check(!(row->hide>0)&&!(ObjTypeOpt(obj_timeline,DsList(row->part_list).Value(0).ToInt())->hide>0),"native painting visibility did not restore");
			check(draw("restored")==images,"native litematic hide restore pixels changed");
			std::fprintf(stderr,"LITEMATIC_ENTITY_VISIBILITY mask=%d painting_changed=%d camera_views=4\n",mask,int(hidden!=images));std::fflush(stderr);
			check(hidden!=images,"native painting visibility control failed");
			if(mask<0)
			{
				std::fprintf(stderr,"LITEMATIC_SPONGE_CONTROL source=2 timelines=2 positions=1 painting_changed=1 camera_views=4\n");std::fflush(stderr);
				continue;
			}
			if(mask==0)
			{
				referenceState=liveState;referenceGeometry=geom;referenceImages=images;
			}
			check(geom==referenceGeometry,"native signed extent changed ordinary block geometry");
			const bool exact=count==2&&liveState==referenceState&&images==referenceImages;
			std::fprintf(stderr,"LITEMATIC_ENTITY_ORIGIN mask=%d count=%d state=%d pixels=%d geometry=1\n",mask,count,int(liveState==referenceState),int(images==referenceImages));std::fflush(stderr);
			if(mask==0)check(exact,"native positive-size origin control failed");
			allExact=allExact&&exact;
			history_clear(scope);update();const auto stable=state(true);
			check(project_save(scope),"native litematic initial save failed");const auto initial=read(project);write(directory.filePath("initial-project.json"),initial);
			check(project_load(scope,StringType(project),true),"native litematic first reopen failed");update();draw("reopen-warm");
			check(state(true)==stable&&meshSnapshot()==geom&&draw("reopen")==images&&read(source)==sourceBytes&&project_save(scope),
				"native litematic first reopen changed state, geometry, pixels or source");
			const auto canonical=read(project);write(directory.filePath("canonical-project.json"),canonical);
			check(document(initial)==document(canonical),"native litematic first reopen changed full project JSON");
			auto* r=resource();global::res_edit=r->id;history_clear(scope);
			action_res_block_settings(scope,r->scenery_tl_all_types,r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,
				r->scenery_filter_enabled,r->scenery_filter_mode,array_copy_1d(r->scenery_filter_array));
			check(resource()==r&&!load_active()&&global::_app->history_pos==0&&global::_app->history_amount==1&&state(true)==stable&&meshSnapshot()==geom&&draw("reload")==images,
				"native litematic source reload changed state, history or pixels");
			const VarType entry=global::_app->history.Value(0);
			action_toolbar_undo(scope);check(global::_app->history_pos==1&&global::_app->history.Value(0)==entry&&state(true)==stable&&meshSnapshot()==geom,"native litematic reload undo changed state");
			action_toolbar_redo(scope);check(global::_app->history_pos==0&&global::_app->history.Value(0)==entry&&state(true)==stable&&meshSnapshot()==geom&&draw("redo")==images,"native litematic reload redo changed state");
			check(project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,"native litematic reload changed project or source bytes");
			check(project_load(scope,StringType(project),true),"native litematic second reopen failed");update();draw("second-warm");
			check(state(true)==stable&&meshSnapshot()==geom&&draw("second")==images&&project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,
				"native litematic second reopen changed project bytes, state, geometry or pixels");
			std::fprintf(stderr,"LITEMATIC_ENTITY_LIFECYCLE mask=%d full_json=1 second_bytes=1 source=1 geometry=1 pixels=1 history=1\n",mask);std::fflush(stderr);
		}
		std::fprintf(stderr,"LITEMATIC_ENTITY_ORIGIN_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
		check(allExact,"native litematic signed region entity origin differs from positive control");
		std::fprintf(stderr,"native litematic signed region entity origin exact render history reopen passed\n");std::fflush(stderr);
	}

	static bool RunNativeLitematicEntityOriginTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_LITEMATIC_ENTITY_ORIGIN_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native litematic entity origin startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeLitematicEntityOrigin(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native litematic entity origin failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native litematic entity origin failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativeDimensionRegionFormats(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QTemporaryDir directory(QDir::tempPath()+QString("/dimension-region-formats-XXXXXX"));
		check(directory.isValid(),"native dimension fixture directory missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_DIMENSION_REGION_FORMATS")==1)directory.setAutoRemove(false);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native dimension source read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native dimension directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native dimension source write failed");};
		QMap<QString,QByteArray> sources;
		auto remember=[&](const QString& path){sources[path]=read(path);};
		auto shape=[](int x,int y,int z){return y==64||(x==3&&z==4&&y>=64&&y<67);};
		auto level=[&](const QString& path,bool modern){
			QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& v){out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
			auto tag=[&](quint8 t,const QByteArray& n){out<<t;name(n);};
			auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
			auto string=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
			tag(10,"");tag(10,"Data");string("LevelName","native dimension region formats");integer("version",modern?19133:19132);
			if(modern)
			{
				integer("DataVersion",5009);tag(10,"spawn");string("dimension","minecraft:the_nether");
				tag(11,"pos");out<<qint32(3)<<qint32(8)<<qint32(64)<<qint32(9);
				tag(5,"yaw");out<<quint32(0);tag(5,"pitch");out<<quint32(0);out<<quint8(0);
			}
			else {integer("SpawnX",8);integer("SpawnY",64);integer("SpawnZ",9);}
			out<<quint8(0)<<quint8(0);
			check(out.status()==QDataStream::Ok&&QDir().mkpath(QFileInfo(path).absolutePath())&&Gzip::Compress(bytes,path),"native dimension level.dat write failed");remember(path);
		};
		auto region=[&](const QString& path,bool modern,bool anvil,const QByteArray& material,int legacyId){
			QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& v){out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
			auto tag=[&](quint8 t,const QByteArray& n){out<<t;name(n);};
			auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
			auto string=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
			auto array=[&](const QByteArray& n,const QByteArray& v){tag(7,n);out<<qint32(v.size());check(out.writeRawData(v.constData(),v.size())==v.size(),"native dimension NBT array write failed");};
			tag(10,"");
			if(modern)
			{
				integer("DataVersion",5009);integer("xPos",0);integer("zPos",0);integer("yPos",0);string("Status","minecraft:full");
				tag(9,"sections");out<<quint8(10)<<qint32(1);tag(1,"Y");out<<qint8(4);
				tag(10,"block_states");tag(9,"palette");out<<quint8(8)<<qint32(2);
				name("minecraft:air");name(material);
				QVector<quint64> words(256,0);
				for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)
					if(shape(x,y,z)){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(1)<<(4*(i%16));}
				tag(12,"data");out<<qint32(words.size());for(quint64 word:words)out<<word;
				out<<quint8(0);
				tag(10,"biomes");tag(9,"palette");out<<quint8(8)<<qint32(1);name("minecraft:plains");out<<quint8(0);
				out<<quint8(0);
				tag(9,"block_entities");out<<quint8(10)<<qint32(0);
			}
			else
			{
				tag(10,"Level");integer("xPos",0);integer("zPos",0);
				if(anvil)
				{
					tag(9,"Sections");out<<quint8(10)<<qint32(1);tag(1,"Y");out<<qint8(4);
					QByteArray blocks(4096,char(0));
					for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)if(shape(x,y,z))blocks[(y-64)*256+z*16+x]=char(legacyId);
					array("Blocks",blocks);array("Data",QByteArray(2048,char(0)));out<<quint8(0);
				}
				else
				{
					QByteArray blocks(32768,char(0));
					for(int x=0;x<16;++x)for(int z=0;z<16;++z)for(int y=0;y<128;++y)if(shape(x,y,z))blocks[(x*16+z)*128+y]=char(legacyId);
					array("Blocks",blocks);array("Data",QByteArray(16384,char(0)));
				}
				tag(9,"TileEntities");out<<quint8(10)<<qint32(0);tag(9,"Entities");out<<quint8(10)<<qint32(0);out<<quint8(0);
			}
			out<<quint8(0);
			check(out.status()==QDataStream::Ok,"native dimension region NBT write failed");
			const QByteArray compressed=qCompress(bytes,9).mid(4);check(!compressed.isEmpty(),"native dimension compression failed");
			const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));write(path,header+record);remember(path);
		};
		struct Case {QString label;bool modern;bool overworld;bool empty;bool mixed;};
		const QVector<Case> cases{{"modern-full",true,true,false,false},{"modern-missing-overworld",true,false,false,false},{"modern-empty-overworld",true,false,true,false},
			{"legacy-full",false,true,false,false},{"legacy-mixed",false,true,false,true}};
		const QVector<QString> dims{"overworld","the_nether","the_end"};
		const QByteArray material[]={"minecraft:stone","minecraft:netherrack","minecraft:end_stone"};
		const int legacyId[]={1,87,121};
		bool allExact=true;
		QMap<QString,QByteArray> referenceGeometry;QMap<QString,QImage> referenceImages;
		for(const auto& fixture:cases)
		{
			project_reset(scope);
			const QString world=directory.filePath(fixture.label);
			level(QDir(world).filePath("level.dat"),fixture.modern);
			const QString legacyPaths[]={"/region","/DIM-1/region","/DIM1/region"};
			QString paths[3],extensions[3];
			for(int n=0;n<3;++n)
			{
				paths[n]=fixture.modern?QDir(world).filePath("dimensions/minecraft/"+dims[n]+"/region"):world+legacyPaths[n];
				const bool anvil=fixture.modern||(fixture.mixed&&n==0);
				extensions[n]=anvil?".mca":".mcr";
				if(n==0&&!fixture.overworld)
				{
					if(fixture.empty)check(QDir().mkpath(paths[n]),"native empty overworld directory missing");
					continue;
				}
				region(QDir(paths[n]).filePath("r.0.0"+extensions[n]),fixture.modern,anvil,material[n],legacyId[n]);
				if(fixture.modern&&fixture.overworld&&n>0)
					region(QDir(world+legacyPaths[n]).filePath("r.0.0.mca"),true,true,"minecraft:dirt",3);
			}
			SaveInfo info{};
			check(World::ReadSave(world,info,false)&&!info.hasPlayer&&info.spawnPos.x==8&&info.spawnPos.y==64&&info.spawnPos.z==9&&
				info.spawnDim==(fixture.modern?QString("the_nether"):QString("overworld")),"native dimension spawn metadata differs");
			for(int n=0;n<3;++n)
			{
				if(n==0&&!fixture.overworld)continue;
				project_reset(scope);
				const auto found=info.dimDir.constFind(dims[n]);
				const bool detected=found!=info.dimDir.constEnd()&&found->exists()&&!found->isEmpty();
				if(detected)check(QDir::cleanPath(found->absolutePath())==QDir::cleanPath(paths[n])&&found->nameFilters()==QStringList{"*"+extensions[n]},"native dimension path or extension changed");
				const QString folder=directory.filePath(fixture.label+"-"+dims[n]+"-project");
				check(QDir().mkpath(folder),"native dimension project folder missing");
				const QString source=QDir(folder).filePath(fixture.modern?"selection.schem":"selection.schematic"),project=QDir(folder).filePath("selection.miproject");
				bool exported=false;
				try{World::ExportLocalSchematic(world,dims[n],WorldBox({2,64,3},{6,67,7}),source);exported=true;}
				catch(const QString& error){check(!detected&&error=="World dimension not found","native dimension export unexpected error: "+error);}
				check(detected==exported,"native dimension discovery and export disagree");
				std::fprintf(stderr,"DIMENSION_REGION_FORMAT case=%s dim=%s detected=%d exported=%d\n",qPrintable(fixture.label),qPrintable(dims[n]),int(detected),int(exported));std::fflush(stderr);
				if(!exported){allExact=false;continue;}
				const QByteArray sourceBytes=read(source);
				QByteArray uncompressed;check(Gzip::Decompress(StringType(source),uncompressed),"native exported schematic gzip failed");
				NbtStream stream(uncompressed);stream.stripNamespace=false;NbtCompound document(stream);
				NbtCompound* schematic=fixture.modern?document.Compound("Schematic"):&document;
				check(schematic->Short("Width")==4&&schematic->Short("Height")==3&&schematic->Short("Length")==4,"native dimension export selection bounds changed");
				NbtCompound* palette=fixture.modern?schematic->Compound("Blocks")->Compound("Palette"):nullptr;
				auto& data=fixture.modern?schematic->Compound("Blocks")->ByteArray("Data"):schematic->ByteArray("Blocks");
				check(data.Size()==48,"native dimension export block count differs");
				const int positive=fixture.modern?palette->Int(StringType(QString::fromUtf8(material[n]))):legacyId[n];
				const int empty=fixture.modern?palette->Int("minecraft:air"):0;
				check(positive!=empty,"native dimension block palette missing");
				for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
					check(uint8_t(data[(y-64)*16+(z-3)*4+x-2])==(shape(x,y,z)?positive:empty),"native dimension exported selection coordinate differs");
				global::_app->project_folder=StringType(folder);global::_app->project_file=StringType(project);global::_app->project_name=StringType("dimension selection");
				auto* res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));check(res,"native dimension scenery resource missing");const VarType resSave=res->save_id;
				res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;
				res_load(ScopeAny(res->id));project_reset_loaded(scope);check(res->ready&&res->block_meshes.Size()>0,"native dimension scenery resource not loaded");
				auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);check(bench,"native dimension bench missing");
				const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,replace=global::_app->setting_scenery_replace_ground;
				const auto before=Object::GetAll(ID_obj_timeline);
				bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
				action_bench_create(scope,e_bench_button_CREATE,false);
				global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
				obj_timeline* root=nullptr;
				for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
				check(root,"native dimension scenery root missing");const VarType rootSave=root->save_id;
				auto lookup=[&]{auto* row=ObjTypeOpt(obj_timeline,save_id_find(rootSave).ToInt());check(row,"native dimension scenery identity missing");return row;};
				auto resource=[&]{auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native dimension resource identity missing");return row;};
				auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;tl_update_matrix(scope);app_update_animate(scope,false,null_,true);};
				auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
					const VarType oldFrom=global::_app->cam_work_from,oldXY=global::_app->cam_work_angle_look_xy,oldZ=global::_app->cam_work_angle_look_z,
						oldRoll=global::_app->cam_work_roll,oldFov=global::_app->setting_work_camera_fov;
					VecType center=point3D_mul_matrix(point3D(32,32,24),lookup()->matrix),dir(0,1,0),from=center-dir*112;
					int angle=-1;for(int test:{0,90,180,270})if(std::abs(lengthdir_x(1.0,test+180)-dir.Real(X_))<.001&&std::abs(lengthdir_y(1.0,test+180)-dir.Real(Y_))<.001)angle=test;
					check(angle>=0,"native dimension camera direction missing");
					global::_app->cam_work_from=point3D(from.Real(X_),from.Real(Y_),from.Real(Z_));global::_app->cam_work_angle_look_xy=angle;
					global::_app->cam_work_angle_look_z=0;global::_app->cam_work_roll=0;global::_app->setting_work_camera_fov=45;
					const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;const IntType oldView=global::render_view_current;
					global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
					global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
					app_update_cameras(e_renderer_STANDARD,false);const IntType surf=surface_require(null_,320,180);render_start(scope,surf,null_,StringType("image"),320,180);
					const VecType actualFrom=point3D(global::cam_from.Value(X_),global::cam_from.Value(Y_),global::cam_from.Value(Z_));
					const VecType actualTo=point3D(global::cam_to.Value(X_),global::cam_to.Value(Y_),global::cam_to.Value(Z_));
					check((actualFrom-from).GetLength()<.001&&(actualTo-actualFrom-dir).GetLength()<.001,"native dimension actual camera transform differs");
					render_high(scope);const IntType rendered=render_done();const QString png=QDir(folder).filePath(label+".png");
					check(surface_save(rendered,StringType(png)),"native dimension render save failed");surface_free(rendered);
					QImage image(png);check(image.size()==QSize(320,180),"native dimension render dimensions differ");
					global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
					global::_app->cam_work_from=oldFrom;global::_app->cam_work_angle_look_xy=oldXY;global::_app->cam_work_angle_look_z=oldZ;global::_app->cam_work_roll=oldRoll;global::_app->setting_work_camera_fov=oldFov;
					return image.convertToFormat(QImage::Format_RGBA8888);
				};
				update();draw("warm");const auto image=draw("reference");const auto geometry=meshSnapshot();
				check(draw("repeat")==image,"native dimension repeated render differs");
				action_tl_hide(scope,lookup()->id);update();check(draw("hidden")!=image,"native dimension scenery render positive failed");
				action_tl_hide(scope,lookup()->id);update();check(draw("restored")==image,"native dimension visibility restoration differs");
				const QString key=(fixture.modern?QString("modern-"):QString("legacy-"))+dims[n];
				if(referenceImages.contains(key))check(referenceImages.value(key)==image&&referenceGeometry.value(key)==geometry,"native dimension format changed geometry or pixels");
				else{referenceImages[key]=image;referenceGeometry[key]=geometry;}
				history_clear(scope);update();check(project_save(scope),"native dimension initial project save failed");
				const auto initial=read(project);
				auto parse=[&](const QByteArray& bytes){QJsonParseError e;auto d=QJsonDocument::fromJson(bytes,&e);check(e.error==QJsonParseError::NoError&&d.isObject(),"native dimension project JSON invalid");return d.object();};
				check(project_load(scope,StringType(project),true),"native dimension first reopen failed");update();draw("first-warm");
				check(meshSnapshot()==geometry&&draw("first")==image&&read(source)==sourceBytes&&project_save(scope),"native dimension first reopen changed scene");
				const auto canonical=read(project);check(parse(initial)==parse(canonical),"native dimension project JSON changed first reopen");
				auto* r=resource();global::res_edit=r->id;history_clear(scope);
				action_res_block_settings(scope,r->scenery_tl_all_types,r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,r->scenery_filter_enabled,r->scenery_filter_mode,array_copy_1d(r->scenery_filter_array));
				check(resource()==r&&!load_active()&&global::_app->history_pos==0&&global::_app->history_amount==1&&meshSnapshot()==geometry&&draw("reload")==image,"native dimension resource reload differs");
				const VarType entry=global::_app->history.Value(0);
				action_toolbar_undo(scope);check(global::_app->history_pos==1&&global::_app->history.Value(0)==entry&&meshSnapshot()==geometry,"native dimension undo differs");
				action_toolbar_redo(scope);check(global::_app->history_pos==0&&global::_app->history.Value(0)==entry&&meshSnapshot()==geometry&&draw("redo")==image,"native dimension redo differs");
				check(project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,"native dimension reload changed project or schematic");
				check(project_load(scope,StringType(project),true),"native dimension second reopen failed");update();draw("second-warm");
				check(meshSnapshot()==geometry&&draw("second")==image&&project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,"native dimension second reopen changed scene or bytes");
				for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native dimension source world modified");
				std::fprintf(stderr,"DIMENSION_REGION_LIFECYCLE case=%s dim=%s coordinates=1 geometry=1 pixels=1 history=1 full_json=1 second_bytes=1 source=1\n",qPrintable(fixture.label),qPrintable(dims[n]));std::fflush(stderr);
			}
		}
		std::fprintf(stderr,"DIMENSION_REGION_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
		check(allExact,"native dimension-specific region format not discovered");
		std::fprintf(stderr,"native independent dimension region format selection export render history reopen passed\n");std::fflush(stderr);
	}

	static bool RunNativeDimensionRegionFormatsTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_DIMENSION_REGION_FORMATS_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native dimension region formats startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeDimensionRegionFormats(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native dimension region formats failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native dimension region formats failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static bool RunNativeDimensionPreviewIdentityTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_DIMENSION_PREVIEW_IDENTITY_TEST")==1;
		if(!enabled)return false;
		static QElapsedTimer deadline;
		static int phase=0,index=0;
		static bool allExact=true;
		if(phase<0)return true;
		if(!deadline.isValid())deadline.start();
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		try
		{
			check(deadline.elapsed()<180000,"native dimension preview identity timeout");
			if(!global::_app||!Region::loader||load_active()||global::mc_res==null_||!World::preview)return true;
			auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
			if(!mc||!mc->ready)return true;
			ScopeAny scope(global::_app->id);
			static QTemporaryDir directory(QDir::tempPath()+QString("/dimension-preview-identity-XXXXXX"));
			static QMap<QString,QByteArray> sources,referenceMesh,referenceExport;
			struct Selection {QString label,root,dim,region;bool modern,misleading;};
			static QVector<Selection> selections;
			auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native dimension preview source read failed");return f.readAll();};
			auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native dimension preview source directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native dimension preview source write failed");};
			const int xPos[]={3,10,3,10},yPos[]={2,2,114,114},zPos[]={4,10,4,10};
			auto level=[&](bool modern){
				QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
				auto name=[&](const QByteArray& v){out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
				auto tag=[&](quint8 t,const QByteArray& n){out<<t;name(n);};
				auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
				auto string=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
				tag(10,"");tag(10,"Data");string("LevelName","native dimension preview identity");integer("version",19133);integer("DataVersion",modern?5009:2975);
				if(modern){tag(10,"spawn");string("dimension","minecraft:overworld");tag(11,"pos");out<<qint32(3)<<qint32(8)<<qint32(64)<<qint32(8);tag(5,"yaw");out<<quint32(0);tag(5,"pitch");out<<quint32(0);out<<quint8(0);}
				else{integer("SpawnX",8);integer("SpawnY",64);integer("SpawnZ",8);}
				out<<quint8(0)<<quint8(0);check(out.status()==QDataStream::Ok,"native dimension preview level NBT write failed");return bytes;
			};
			auto region=[&](bool modern){
				QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
				auto name=[&](const QByteArray& v){out<<quint16(v.size());if(!v.isEmpty())out.writeRawData(v.constData(),v.size());};
				auto tag=[&](quint8 t,const QByteArray& n){out<<t;name(n);};
				auto integer=[&](const QByteArray& n,int v){tag(3,n);out<<qint32(v);};
				auto string=[&](const QByteArray& n,const QByteArray& v){tag(8,n);name(v);};
				tag(10,"");integer("DataVersion",modern?5009:2975);integer("xPos",0);integer("zPos",0);integer("yPos",0);string("Status",modern?"minecraft:full":"full");
				tag(9,"sections");out<<quint8(10)<<qint32(2);
				for(int section:{0,7})
				{
					tag(1,"Y");out<<qint8(section);tag(10,"block_states");tag(9,"palette");out<<quint8(modern?8:10)<<qint32(3);
					for(const QByteArray& id:{QByteArray("minecraft:air"),QByteArray("minecraft:bedrock"),QByteArray("minecraft:stone")})
						if(modern)name(id);else{string("Name",id);out<<quint8(0);}
					QVector<quint64> words(256,0);
					for(int b=0;b<4;++b)if(int(yPos[b]/16)==section)
					{
						const int i=(yPos[b]%16)*256+zPos[b]*16+xPos[b];
						words[i/16]|=quint64(b%2?2:1)<<(4*(i%16));
					}
					tag(12,"data");out<<qint32(words.size());for(quint64 word:words)out<<word;
					out<<quint8(0);tag(10,"biomes");tag(9,"palette");out<<quint8(8)<<qint32(1);name("minecraft:plains");out<<quint8(0);
					tag(7,"SkyLight");out<<qint32(2048);QByteArray light(2048,char(255));check(out.writeRawData(light.constData(),light.size())==light.size(),"native dimension preview sky write failed");
					out<<quint8(0);
				}
				tag(9,"block_entities");out<<quint8(10)<<qint32(0);out<<quint8(0);
				check(out.status()==QDataStream::Ok,"native dimension preview chunk NBT write failed");
				const QByteArray compressed=qCompress(bytes,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
				QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
				QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
				record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));return header+record;
			};
			auto begin=[&]{
				const auto& item=selections[index];
				world_import_begin(scope,true,null_);world_import_select_world(scope,StringType(item.root),StringType(item.dim),false);phase=1;
			};
			if(phase==0)
			{
				if(global::_app->window_state!=""||Region::loader->IsActive()||Region::loader->HasPause()||!World::regions.isEmpty())return true;
				popup_close(scope);project_reset(scope);
				check(directory.isValid(),"native dimension preview fixture directory missing");
				if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_DIMENSION_PREVIEW_IDENTITY")==1)directory.setAutoRemove(false);
				const QString dims[]={"overworld","the_nether","the_end"},legacy[]={"region","DIM-1/region","DIM1/region"};
				for(bool modern:{false,true})
				{
					const QString format=modern?"modern":"legacy";const auto regionBytes=region(modern),levelBytes=level(modern);
					for(bool misleading:{false,true})
					{
						const QString root=directory.filePath(format+(misleading?(modern?"/the_nether/world":"/DIM-1/world"):"/control/world"));
						check(QDir().mkpath(root),"native dimension preview world directory missing");
						const auto levelPath=QDir(root).filePath("level.dat");
						check(Gzip::Compress(levelBytes,levelPath),"native dimension preview level write failed");
						sources[levelPath]=read(levelPath);
						if(misleading){QByteArray a,b;check(Gzip::Decompress(StringType(levelPath),a)&&Gzip::Decompress(StringType(directory.filePath(format+"/control/world/level.dat")),b)&&a==levelBytes&&a==b,"native dimension preview root contents differ");}
						for(int d=0;d<3;++d)
						{
							const QString path=QDir(root).filePath(modern?"dimensions/minecraft/"+dims[d]+"/region":legacy[d]);
							const auto file=QDir(path).filePath("r.0.0.mca");write(file,regionBytes);sources[file]=read(file);
							check(sources[file]==regionBytes,"native dimension preview region bytes differ");
							selections.append({format+(misleading?"-ancestor":"-control"),root,dims[d],path,modern,misleading});
						}
					}
				}
				begin();return true;
			}
			const auto& item=selections[index];
			if(phase==1)
			{
				if(!Region::loader->IsActive()||Region::loader->HasPause()||World::preview->mode!=Preview::DEFAULT||
					World::currentRegionsDir.absolutePath()!=item.region||World::regions.size()!=1)return true;
				auto* r=World::regions.first();
				if(r->loadStatus!=Region::LOADED||r->meshStatus!=Region::READY)return true;
				check(World::preview->dimension==item.dim&&r->generated[Region::FIRST]&&r->numChunks==1,"native dimension preview identity setup differs");
				int counts[4]={};
				for(int n=0;n<4;++n)
				{
					auto* section=r->loadedSections[(yPos[n]/16-CHUNK_SECTION_MIN)*REGION_SECTIONS_XZ];
					check(section&&section->GetPreviewState({xPos[n],yPos[n]%16,zPos[n]},Region::FIRST).IsBlock(),"native dimension preview source block missing");
				}
				auto& mesh=r->meshData[Region::DEFAULT].mesh;
				check(mesh.HasBuffers()&&mesh.numIndices>0&&mesh.numIndices%3==0&&mesh.vertexData.Size()>=mesh.numVertices&&mesh.indexData.Size()>=mesh.numIndices,"native dimension preview actual GPU mesh missing");
				QVector<QByteArray> triangles;
				for(IntType i=0;i<mesh.numIndices;i+=3)
				{
					int owner=-1;QByteArray triangle;QDataStream bytes(&triangle,QIODevice::WriteOnly);
					for(int c=0;c<3;++c)
					{
						const auto v=mesh.indexData.Value(i+c);check(v<mesh.numVertices,"native dimension preview mesh index out of range");
						const auto& vertex=mesh.vertexData.Value(v);const int x=vertex.pos>>20,y=((vertex.pos>>10)&1023)+CHUNK_HEIGHT_MIN,z=vertex.pos&1023;
						int hit=-1;for(int b=0;b<4;++b)if(x>=xPos[b]&&x<=xPos[b]+1&&y>=yPos[b]&&y<=yPos[b]+1&&z>=zPos[b]&&z<=zPos[b]+1)hit=b;
						check(hit>=0&&(owner<0||owner==hit),"native dimension preview mesh triangle outside owned block");
						owner=hit;bytes<<quint32(vertex.pos)<<quint32(vertex.data);
					}
					++counts[owner];triangles.append(triangle);
				}
				check(counts[0]==0&&counts[1]==12&&counts[3]==12&&(counts[2]==0||counts[2]==12),"native dimension preview lower bedrock/stone controls differ");
				std::sort(triangles.begin(),triangles.end());QByteArray geometry;for(const auto& triangle:triangles)geometry+=triangle;
				const QString key=(item.modern?QString("modern-"):QString("legacy-"))+item.dim;
				if(!item.misleading)referenceMesh[key]=geometry;
				else check(referenceMesh.contains(key),"native dimension preview comparison missing");
				const int expected=item.dim=="the_nether"?0:12;
				if(!item.misleading)check(counts[2]==expected&&r->dimName==item.dim,"native dimension preview ordinary path control differs");
				const bool meshExact=!item.misleading||referenceMesh[key]==geometry;
				const bool exact=counts[2]==expected&&r->dimName==item.dim&&meshExact;
				allExact=allExact&&exact;
				std::fprintf(stderr,"DIMENSION_PREVIEW_MESH case=%s dim=%s inferred=%s lower_bedrock=%d lower_stone=%d upper_bedrock=%d upper_stone=%d same=%d exact=%d\n",
					qPrintable(item.label),qPrintable(item.dim),qPrintable(r->dimName),counts[0],counts[1],counts[2],counts[3],int(meshExact),int(exact));std::fflush(stderr);
				world_import_cancel();phase=2;return true;
			}
			if(Region::loader->IsActive()||Region::loader->HasPause()||!World::regions.isEmpty()||global::_app->window_state!="")return true;
			const auto output=directory.filePath(item.label+"-"+item.dim+".schem");
			World::ExportLocalSchematic(item.root,item.dim,WorldBox({0,0,0},{16,128,16}),output);
			QByteArray raw;check(Gzip::Decompress(StringType(output),raw),"native dimension preview schematic read failed");
			NbtStream stream(raw);stream.stripNamespace=false;NbtCompound doc(stream);
			auto* schematic=doc.Compound("Schematic");check(schematic->Short("Width")==16&&schematic->Short("Height")==128&&schematic->Short("Length")==16,"native dimension preview export bounds differ");
			auto* blocks=schematic->Compound("Blocks"),*palette=blocks->Compound("Palette");
			const int air=palette->Int("minecraft:air"),bedrock=palette->Int("minecraft:bedrock"),stone=palette->Int("minecraft:stone");
			check(air!=bedrock&&air!=stone&&stone!=bedrock,"native dimension preview schematic palette differs");
			const auto& data=blocks->ByteArray("Data");
			check(data.Size()==16*128*16,"native dimension preview schematic data size differs");
			for(int y=0;y<128;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x)
			{
				int expected=air;for(int b=0;b<4;++b)if(x==xPos[b]&&y==yPos[b]&&z==zPos[b])expected=b%2?stone:bedrock;
				check(uint8_t(data.Value(y*256+z*16+x))==expected,"native dimension preview export block differs");
			}
			QDataStream input(raw);input.setByteOrder(QDataStream::BigEndian);
			auto take=[&](int size){
				check(size>=0&&size<=raw.size(),"native dimension preview NBT length invalid");
				QByteArray bytes(size,char(0));
				if(size)check(input.readRawData(bytes.data(),size)==size,"native dimension preview NBT truncated");
				return bytes;
			};
			auto name=[&]{quint16 size=0;input>>size;check(input.status()==QDataStream::Ok,"native dimension preview NBT name truncated");return take(size);};
			auto length=[&]{qint32 size=0;input>>size;check(input.status()==QDataStream::Ok&&size>=0&&size<=raw.size(),"native dimension preview NBT count invalid");return size;};
			std::function<QByteArray(quint8)> canonicalTag=[&](quint8 type){
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);out<<type;
				switch(type)
				{
					case TAG_SHORT:{qint16 value=0;input>>value;out<<value;break;}
					case TAG_INT:{qint32 value=0;input>>value;out<<value;break;}
					case TAG_BYTE_ARRAY:{out<<take(length());break;}
					case TAG_INT_ARRAY:{const auto count=length();out<<count;for(int j=0;j<count;++j){qint32 value=0;input>>value;out<<value;}break;}
					case TAG_LIST:{
						quint8 child=0;input>>child;const auto count=length();out<<child<<count;
						for(int j=0;j<count;++j)out<<canonicalTag(child);
						break;
					}
					case TAG_COMPOUND:{
						QMap<QByteArray,QByteArray> children;
						for(;;)
						{
							quint8 child=0;input>>child;check(input.status()==QDataStream::Ok,"native dimension preview NBT compound truncated");
							if(child==TAG_END)break;
							const auto field=name();check(!children.contains(field),"native dimension preview NBT duplicate field");
							children.insert(field,canonicalTag(child));
						}
						out<<qint32(children.size());for(auto it=children.constBegin();it!=children.constEnd();++it)out<<it.key()<<it.value();
						break;
					}
					default:check(false,"native dimension preview unexpected NBT tag type");
				}
				check(input.status()==QDataStream::Ok&&out.status()==QDataStream::Ok,"native dimension preview NBT value truncated");return result;
			};
			quint8 rootType=0;input>>rootType;check(rootType==TAG_COMPOUND&&name().isEmpty(),"native dimension preview NBT root changed");
			const auto canonical=canonicalTag(rootType);check(input.atEnd(),"native dimension preview trailing NBT data");
			const QString key=(item.modern?QString("modern-"):QString("legacy-"))+item.dim;
			if(!item.misleading)referenceExport[key]=canonical;else check(referenceExport.value(key)==canonical,"native dimension preview typed NBT export differs by path");
			for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native dimension preview modified source world");
			std::fprintf(stderr,"DIMENSION_PREVIEW_EXPORT case=%s dim=%s blocks=4 coordinates=1 exact=1 source=1 closed=1 typed_nbt=1\n",qPrintable(item.label),qPrintable(item.dim));std::fflush(stderr);
			if(++index<selections.size()){begin();return true;}
			std::fprintf(stderr,"DIMENSION_PREVIEW_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
			check(allExact,"native preview inferred dimension from ancestor path");
			std::fprintf(stderr,"native selected dimension preview mesh export and async close passed\n");std::fflush(stderr);
			phase=-1;qApp->exit(0);return true;
		}
		catch(const QString& msg){std::fprintf(stderr,"native dimension preview identity failed: %s\n",qPrintable(msg));std::fflush(stderr);phase=-1;qApp->exit(1);return true;}
		catch(const std::exception& msg){std::fprintf(stderr,"native dimension preview identity failed: %s\n",msg.what());std::fflush(stderr);phase=-1;qApp->exit(1);return true;}
	}


	static void CheckNativeGrassAlias(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QTemporaryDir directory(QDir::tempPath()+QString("/grass-alias-XXXXXX"));
		check(directory.isValid(),"native dimension fixture directory missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_GRASS_ALIAS")==1)directory.setAutoRemove(false);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native dimension source read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native dimension directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native dimension source write failed");};
		QMap<QString,QByteArray> sources;
		auto remember=[&](const QString& path){sources[path]=read(path);};

		const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
		check(assets&&DsMap(assets->block_id_map).Contains("minecraft:short_grass"),"native short grass asset control missing");
		check(Preview::mcBlockIdStyleIndexMap.contains("short_grass")&&Preview::filteredMcBlockIdStyleIndexMap.contains("short_grass"),"native short grass preview style missing");
		const auto currentStyle=Preview::filteredMcBlockIdStyleIndexMap.value("short_grass");
		check(currentStyle<BlockStyle::blockPreviewStates.Size(),"native short grass preview style index invalid");
		const bool currentPreviewBlock=BlockStyle::blockPreviewStates.Value(currentStyle).IsBlock();
		std::fprintf(stderr,"GRASS_ALIAS_PREVIEW current_style=%u expected_block=%d\n",unsigned(currentStyle),int(currentPreviewBlock));std::fflush(stderr);
		auto blockIndex=[](int x,int y,int z,int plant){return y==64?1:((y==65&&x==3&&z==4)?plant:0);};
		auto makeWorld=[&](const QString& folder,const QByteArray& plant,int version){
			auto name=[](QDataStream& out,const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](QDataStream& out,quint8 type,const QByteArray& field){out<<type;name(out,field);};
			auto integer=[&](QDataStream& out,const QByteArray& field,int value){tag(out,3,field);out<<qint32(value);};
			auto string=[&](QDataStream& out,const QByteArray& field,const QByteArray& value){tag(out,8,field);name(out,value);};
			QByteArray level;QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			tag(out,10,"");tag(out,10,"Data");string(out,"LevelName","native grass alias");integer(out,"version",19133);integer(out,"DataVersion",version);
			integer(out,"SpawnX",8);integer(out,"SpawnY",64);integer(out,"SpawnZ",8);out<<quint8(0)<<quint8(0);
			const QString levelFile=QDir(folder).filePath("level.dat");
			check(QDir().mkpath(folder)&&Gzip::Compress(level,levelFile),"native grass level write failed");remember(levelFile);
			QByteArray data;QDataStream chunk(&data,QIODevice::WriteOnly);chunk.setByteOrder(QDataStream::BigEndian);
			tag(chunk,10,"");integer(chunk,"DataVersion",version);integer(chunk,"xPos",0);integer(chunk,"zPos",0);integer(chunk,"yPos",0);string(chunk,"Status","full");
			tag(chunk,9,"sections");chunk<<quint8(10)<<qint32(1);tag(chunk,1,"Y");chunk<<qint8(4);
			tag(chunk,10,"block_states");tag(chunk,9,"palette");chunk<<quint8(10)<<qint32(plant.isEmpty()?2:3);
			for(const auto& id:QVector<QByteArray>{"minecraft:air","minecraft:grass_block"}){string(chunk,"Name",id);chunk<<quint8(0);}
			if(!plant.isEmpty()){string(chunk,"Name",plant);chunk<<quint8(0);}
			QVector<quint64> words(256,0);for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(blockIndex(x,y,z,plant.isEmpty()?0:2))<<(4*(i%16));}
			tag(chunk,12,"data");chunk<<qint32(words.size());for(quint64 word:words)chunk<<word;
			chunk<<quint8(0);tag(chunk,10,"biomes");tag(chunk,9,"palette");chunk<<quint8(8)<<qint32(1);name(chunk,"minecraft:plains");chunk<<quint8(0);
			tag(chunk,7,"SkyLight");chunk<<qint32(2048);QByteArray light(2048,char(255));check(chunk.writeRawData(light.constData(),light.size())==light.size(),"native grass sky write failed");
			chunk<<quint8(0);tag(chunk,9,"block_entities");chunk<<quint8(10)<<qint32(0);chunk<<quint8(0);
			check(out.status()==QDataStream::Ok&&chunk.status()==QDataStream::Ok,"native grass world NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));
			const auto file=QDir(folder).filePath("region/r.0.0.mca");write(file,header+record);remember(file);return file;
		};

		auto legacyRegion=[&](const QString& file){
			QByteArray data;QDataStream out(&data,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](quint8 type,const QByteArray& field){out<<type;name(field);};
			auto integer=[&](const QByteArray& field,int value){tag(3,field);out<<qint32(value);};
			auto array=[&](const QByteArray& field,const QByteArray& value){tag(7,field);out<<qint32(value.size());check(out.writeRawData(value.constData(),value.size())==value.size(),"native legacy region array write failed");};
			tag(10,"");tag(10,"Level");integer("xPos",0);integer("zPos",0);
			QByteArray blocks(32768,char(0));
			for(int x=0;x<16;++x)for(int z=0;z<16;++z)for(int y=0;y<128;++y)
				if(y==64)blocks[(x*16+z)*128+y]=char(1);else if(x==3&&z==4&&y==65)blocks[(x*16+z)*128+y]=char(87);
			array("Blocks",blocks);array("Data",QByteArray(16384,char(0)));array("SkyLight",QByteArray(16384,char(255)));array("BlockLight",QByteArray(16384,char(0)));
			tag(9,"TileEntities");out<<quint8(10)<<qint32(0);tag(9,"Entities");out<<quint8(10)<<qint32(0);
			out<<quint8(0)<<quint8(0);check(out.status()==QDataStream::Ok,"native legacy region NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));write(file,header+record);remember(file);
		};
		auto decoys=[&](const QString& path){
			for(const QString file:{"backup.mca","backup.mcr","note.txt"})
			{
				const auto target=QDir(path).filePath(file);write(target,QByteArray("nonregion data"));remember(target);
			}
			for(const QString folder:{"r.2.2.mca","r.2.2.mcr"})check(QDir().mkpath(QDir(path).filePath(folder)),"native region decoy directory missing");
		};
		auto inventory=[&](const QString& label,const QString& world,const QString& expected){
			const auto path=QDir(world).filePath("region");SaveInfo info{};
			check(World::ReadSave(world,info,false),"native region discovery world metadata failed");
			const auto filter=expected.endsWith(".mca")?QString("*.mca"):QString("*.mcr");
			const bool discovery=info.dimDir.value("overworld").nameFilters()==QStringList{filter};
			World::Open(QDir(path),QString("fixture:custom"));
			QStringList names;bool custom=true;
			for(auto* region:World::regions){names.append(QFileInfo(region->filename).fileName());custom=custom&&region->dimName=="fixture:custom";}
			const bool exact=names==QStringList{expected}&&custom&&World::currentRegionsDir.nameFilters()==QStringList{filter};
			std::fprintf(stderr,"GRASS_REGION_INVENTORY case=%s count=%d files=%s discovery=%d custom=%d exact=%d\n",qPrintable(label),int(names.size()),qPrintable(names.join(",")),int(discovery),int(custom),int(exact));std::fflush(stderr);
			World::Close();check(discovery&&exact&&World::regions.isEmpty(),"native world region enumeration admitted nonregion or wrong extension");
		};
		{
			const auto world=directory.filePath("legacy-fallback-world"),path=QDir(world).filePath("region");
			check(QDir().mkpath(path),"native region fallback folder missing");
			QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](quint8 type,const QByteArray& field){out<<type;name(field);};
			auto integer=[&](const QByteArray& field,int value){tag(3,field);out<<qint32(value);};
			tag(10,"");tag(10,"Data");tag(8,"LevelName");name("native region fallback");integer("version",19132);integer("SpawnX",8);integer("SpawnY",64);integer("SpawnZ",8);out<<quint8(0)<<quint8(0);
			const auto levelFile=QDir(world).filePath("level.dat");check(Gzip::Compress(bytes,levelFile),"native fallback level write failed");remember(levelFile);
			legacyRegion(QDir(path).filePath("r.0.0.mcr"));decoys(path);
			const auto empty=QDir(path).filePath("r.0.0.mca");write(empty,QByteArray());remember(empty);
			inventory("legacy-fallback",world,"r.0.0.mcr");
			const auto source=directory.filePath("legacy-fallback.schematic");
			World::ExportLocalSchematic(world,"overworld",WorldBox({2,64,3},{6,67,7}),source);
			QByteArray raw;check(Gzip::Decompress(StringType(source),raw),"native legacy fallback export missing");
			NbtStream stream(raw);NbtCompound output(stream);check(output.Short("Width")==4&&output.Short("Height")==3&&output.Short("Length")==4,"native legacy fallback dimensions differ");
			const auto& data=output.ByteArray("Blocks");check(data.Size()==48,"native legacy fallback block count differs");
			for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
				check(uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==(y==64?1:((y==65&&x==3&&z==4)?87:0)),"native legacy fallback coordinates differ");
			remember(source);std::fprintf(stderr,"GRASS_REGION_FALLBACK raw=1 coordinates=1\n");std::fflush(stderr);
		}
		QMap<QString,QByteArray> referenceGeometry;QMap<QString,QImage> referenceImages;
		QMap<QString,bool> previewPlant;
		struct Fixture {QString label;QByteArray plant;int version;bool versionless=false,direct=false;};
		const QVector<Fixture> fixtures{{"air","",3700},{"short","minecraft:short_grass",3700},{"old","minecraft:grass",2975},
			{"old-boundary","minecraft:grass",3692},{"current-old","minecraft:grass",3693},{"versionless","minecraft:grass",2975,true,false},
			{"direct-air","",3700,false,true},{"direct-short","minecraft:short_grass",3700,false,true},{"direct-old","minecraft:grass",2975,false,true}};
		bool allExact=true;
		for(const auto& fixture:fixtures)
		{
			project_reset(scope);const auto world=directory.filePath(fixture.label+"-world"),file=makeWorld(world,fixture.plant,fixture.version);
			if(fixture.direct)
			{
				const auto path=QDir(world).filePath("region");
				legacyRegion(QDir(path).filePath("r.0.0.mcr"));decoys(path);
				inventory(fixture.label,world,"r.0.0.mca");
			}
			{
				Region preview(file,"overworld");preview.Load();
				check(preview.loadStatus==Region::LOADED&&preview.chunks[0]&&!preview.chunks[0]->error&&preview.generated[Region::FIRST],"native grass preview region failed");
				auto* section=preview.loadedSections[(4-CHUNK_SECTION_MIN)*REGION_SECTIONS_XZ];
				check(section&&section->GetPreviewState({3,0,4},Region::FIRST).IsBlock(),"native grass preview floor missing");
				previewPlant[fixture.label]=section->GetPreviewState({3,1,4},Region::FIRST).IsBlock();
			}
			const auto folder=directory.filePath(fixture.label+"-project");check(QDir().mkpath(folder),"native grass project folder missing");
			const auto rawSource=QDir(folder).filePath("selection.schem"),project=QDir(folder).filePath("selection.miproject");
			World::ExportLocalSchematic(world,"overworld",WorldBox({2,64,3},{6,67,7}),rawSource);remember(rawSource);
			QByteArray raw;check(Gzip::Decompress(StringType(rawSource),raw),"native grass exported gzip failed");
			NbtStream input(raw);input.stripNamespace=false;NbtCompound document(input);auto* schematic=document.Compound("Schematic");
			check(schematic->Short("Width")==4&&schematic->Short("Height")==3&&schematic->Short("Length")==4&&schematic->Int("DataVersion")==fixture.version,"native grass export dimensions/version changed");
			auto* blocks=schematic->Compound("Blocks");auto* palette=blocks->Compound("Palette");
			const int air=palette->Int("minecraft:air"),floor=palette->Int("minecraft:grass_block"),plant=fixture.plant.isEmpty()?air:palette->Int(StringType(QString::fromUtf8(fixture.plant)));
			check(palette->value.size()==(fixture.plant.isEmpty()?2:3)&&floor!=air&&(fixture.plant.isEmpty()||plant!=floor&&plant!=air),"native grass export palette changed");
			const auto& data=blocks->ByteArray("Data");check(data.Size()==48,"native grass export volume differs");
			for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
				check(uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==(y==64?floor:((y==65&&x==3&&z==4)?plant:air)),"native grass source block identity or coordinate lost");
			const auto source=fixture.versionless?QDir(folder).filePath("versionless.schem"):rawSource;
			if(fixture.versionless)
			{
				delete schematic->value.take("DataVersion");document.WriteFile(source);
				QByteArray unversioned;check(Gzip::Decompress(StringType(source),unversioned),"native grass versionless source missing");NbtStream versionlessInput(unversioned);versionlessInput.stripNamespace=false;
				NbtCompound versionlessDocument(versionlessInput);check(!versionlessDocument.Compound("Schematic")->HasKey("DataVersion"),"native grass versionless source retained version");
			}
			const auto sourceBytes=read(source);
			global::_app->project_folder=StringType(folder);global::_app->project_file=StringType(project);global::_app->project_name=StringType("dimension selection");
			auto finishDeferred=[&](IntType resourceId){
				QElapsedTimer timer;timer.start();int steps=0;
				auto* popup=ObjTypeOpt(obj_popup,global::_app->popup_loading);check(popup,"native grass deferred popup missing");
				while(popup->load_script!=null_)
				{
					check(timer.elapsed()<30000&&steps<256&&popup->load_object==resourceId&&!popup->load_wait,"native grass deferred load owner, prompt or timeout");
					auto* owner=ObjTypeOpt(obj_resource,resourceId);check(owner,"native grass deferred resource missing");
					global::load_folder=owner->load_directory;
					script_execute(ScopeAny(owner->id),{popup->load_script});++steps;
				}
				check(!load_active(),"native grass deferred load did not finish");return steps;
			};
			obj_resource* res=nullptr;
			if(fixture.direct)
			{
				const auto id=action_res_import_world(scope,StringType("direct-world"),StringType(QDir(world).filePath("region")),
					point3D(2,64,3),point3D(6,67,7),false,e_block_filter_REMOVE,ArrType(),StringType(".schem"));
				res=ObjTypeOpt(obj_resource,id);
				check(res&&res->type==e_res_type_FROM_WORLD&&res->world_regions_dir.QStr()==QDir(world).filePath("region"),"native grass direct world resource missing");
				const int steps=finishDeferred(id);check(steps>0&&res->ready&&res->block_meshes.Size()>0,"native grass direct deferred mesh missing");
				project_reset_loaded(scope);
				std::fprintf(stderr,"GRASS_ALIAS_DIRECT_LOAD case=%s deferred=1 owner=1 ready=1\n",qPrintable(fixture.label));std::fflush(stderr);
			}
			else
			{
				res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));check(res,"native grass scenery resource missing");
				res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;res_load(ScopeAny(res->id));project_reset_loaded(scope);
			}
			check(res&&res->ready&&res->block_meshes.Size()>0,"native grass scenery resource not loaded");const VarType resSave=res->save_id;
				auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);check(bench,"native dimension bench missing");
				const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,replace=global::_app->setting_scenery_replace_ground;
				const auto before=Object::GetAll(ID_obj_timeline);
				bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
				action_bench_create(scope,e_bench_button_CREATE,false);
				global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
				obj_timeline* root=nullptr;
				for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
				check(root,"native dimension scenery root missing");const VarType rootSave=root->save_id;
				auto lookup=[&]{auto* row=ObjTypeOpt(obj_timeline,save_id_find(rootSave).ToInt());check(row,"native dimension scenery identity missing");return row;};
				auto resource=[&]{auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native dimension resource identity missing");return row;};
				auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;tl_update_matrix(scope);app_update_animate(scope,false,null_,true);};
				auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
					const VarType oldFrom=global::_app->cam_work_from,oldXY=global::_app->cam_work_angle_look_xy,oldZ=global::_app->cam_work_angle_look_z,
						oldRoll=global::_app->cam_work_roll,oldFov=global::_app->setting_work_camera_fov;
					VecType center=point3D_mul_matrix(point3D(32,32,24),lookup()->matrix),dir(0,1,0),from=center-dir*112;
					int angle=-1;for(int test:{0,90,180,270})if(std::abs(lengthdir_x(1.0,test+180)-dir.Real(X_))<.001&&std::abs(lengthdir_y(1.0,test+180)-dir.Real(Y_))<.001)angle=test;
					check(angle>=0,"native dimension camera direction missing");
					global::_app->cam_work_from=point3D(from.Real(X_),from.Real(Y_),from.Real(Z_));global::_app->cam_work_angle_look_xy=angle;
					global::_app->cam_work_angle_look_z=0;global::_app->cam_work_roll=0;global::_app->setting_work_camera_fov=45;
					const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;const IntType oldView=global::render_view_current;
					global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
					global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
					app_update_cameras(e_renderer_STANDARD,false);const IntType surf=surface_require(null_,320,180);render_start(scope,surf,null_,StringType("image"),320,180);
					const VecType actualFrom=point3D(global::cam_from.Value(X_),global::cam_from.Value(Y_),global::cam_from.Value(Z_));
					const VecType actualTo=point3D(global::cam_to.Value(X_),global::cam_to.Value(Y_),global::cam_to.Value(Z_));
					check((actualFrom-from).GetLength()<.001&&(actualTo-actualFrom-dir).GetLength()<.001,"native dimension actual camera transform differs");
					render_high(scope);const IntType rendered=render_done();const QString png=QDir(folder).filePath(label+".png");
					check(surface_save(rendered,StringType(png)),"native dimension render save failed");surface_free(rendered);
					QImage image(png);check(image.size()==QSize(320,180),"native dimension render dimensions differ");
					global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
					global::_app->cam_work_from=oldFrom;global::_app->cam_work_angle_look_xy=oldXY;global::_app->cam_work_angle_look_z=oldZ;global::_app->cam_work_roll=oldRoll;global::_app->setting_work_camera_fov=oldFov;
					return image.convertToFormat(QImage::Format_RGBA8888);
				};
				update();draw("warm");const auto image=draw("reference");const auto geometry=meshSnapshot();
				check(draw("repeat")==image,"native dimension repeated render differs");
				action_tl_hide(scope,lookup()->id);update();check(draw("hidden")!=image,"native dimension scenery render positive failed");
				action_tl_hide(scope,lookup()->id);update();check(draw("restored")==image,"native dimension visibility restoration differs");
				
			referenceGeometry[fixture.label]=geometry;referenceImages[fixture.label]=image;
			const auto shortKey=fixture.direct?QString("direct-short"):QString("short"),airKey=fixture.direct?QString("direct-air"):QString("air");
			std::fprintf(stderr,"GRASS_ALIAS_RENDER case=%s preview=%d geometry_short=%d pixels_short=%d geometry_air=%d pixels_air=%d\n",qPrintable(fixture.label),int(previewPlant[fixture.label]),int(referenceGeometry[shortKey]==geometry),int(referenceImages[shortKey]==image),int(referenceGeometry[airKey]==geometry),int(referenceImages[airKey]==image));std::fflush(stderr);
			if(fixture.label==airKey)check(!previewPlant[fixture.label],"native grass air control became block");
			else if(fixture.label==shortKey)check(previewPlant[fixture.label]==currentPreviewBlock&&geometry!=referenceGeometry[airKey]&&image!=referenceImages[airKey],"native short grass positive missing");
			else if(fixture.label=="current-old")
				check(!previewPlant[fixture.label]&&geometry==referenceGeometry[airKey]&&image==referenceImages[airKey],"native current unknown grass incorrectly aliased");
			else allExact=allExact&&previewPlant[fixture.label]==previewPlant[shortKey]&&geometry==referenceGeometry[shortKey]&&image==referenceImages[shortKey];
			history_clear(scope);update();check(project_save(scope),"native dimension initial project save failed");
				if(fixture.direct)
				{
					const auto snapshot=QDir(folder).filePath(res->filename.ToStr().QStr());
					QElapsedTimer timer;timer.start();
					while(!QFileInfo(snapshot).isFile()&&timer.elapsed()<10000)QThread::msleep(5);
					QByteArray bytes;check(Gzip::Decompress(StringType(snapshot),bytes),"native grass direct world snapshot missing");
					NbtStream input(bytes);input.stripNamespace=false;NbtCompound doc(input);auto* body=doc.Compound("Schematic");
					auto* savedBlocks=body->Compound("Blocks");auto* savedPalette=savedBlocks->Compound("Palette");
					check(body->Int("DataVersion")==fixture.version&&body->Short("Width")==4&&body->Short("Height")==3&&body->Short("Length")==4&&
						savedPalette->value.size()==(fixture.plant.isEmpty()?2:3),"native grass direct raw snapshot dimensions/version changed");
					const int a=savedPalette->Int("minecraft:air"),f=savedPalette->Int("minecraft:grass_block"),p=fixture.plant.isEmpty()?a:savedPalette->Int(StringType(QString::fromUtf8(fixture.plant)));
					const auto& savedData=savedBlocks->ByteArray("Data");
					check(savedData.Size()==48&&f!=a&&(fixture.plant.isEmpty()||p!=a&&p!=f),"native grass direct raw palette changed");
					for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
						check(uint8_t(savedData.Value((y-64)*16+(z-3)*4+x-2))==(y==64?f:((y==65&&x==3&&z==4)?p:a)),"native grass direct raw block changed");
					std::fprintf(stderr,"GRASS_ALIAS_DIRECT_SNAPSHOT case=%s source_id=1 version=1 coordinates=1\n",qPrintable(fixture.label));std::fflush(stderr);
				}
				const auto initial=read(project);
				auto parse=[&](const QByteArray& bytes){QJsonParseError e;auto d=QJsonDocument::fromJson(bytes,&e);check(e.error==QJsonParseError::NoError&&d.isObject(),"native dimension project JSON invalid");return d.object();};
				check(project_load(scope,StringType(project),true),"native dimension first reopen failed");if(fixture.direct)finishDeferred(save_id_find(resSave).ToInt());update();draw("first-warm");
				check(meshSnapshot()==geometry&&draw("first")==image&&read(source)==sourceBytes&&project_save(scope),"native dimension first reopen changed scene");
				const auto canonical=read(project);check(parse(initial)==parse(canonical),"native dimension project JSON changed first reopen");
				auto* r=resource();global::res_edit=r->id;history_clear(scope);
				action_res_block_settings(scope,r->scenery_tl_all_types,r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,r->scenery_filter_enabled,r->scenery_filter_mode,array_copy_1d(r->scenery_filter_array));
				if(fixture.direct)finishDeferred(save_id_find(resSave).ToInt());
				check(resource()==r&&!load_active()&&global::_app->history_pos==0&&global::_app->history_amount==1&&meshSnapshot()==geometry&&draw("reload")==image,"native dimension resource reload differs");
				const VarType entry=global::_app->history.Value(0);
				action_toolbar_undo(scope);if(fixture.direct)finishDeferred(save_id_find(resSave).ToInt());check(global::_app->history_pos==1&&global::_app->history.Value(0)==entry&&meshSnapshot()==geometry,"native dimension undo differs");
				action_toolbar_redo(scope);if(fixture.direct)finishDeferred(save_id_find(resSave).ToInt());check(global::_app->history_pos==0&&global::_app->history.Value(0)==entry&&meshSnapshot()==geometry&&draw("redo")==image,"native dimension redo differs");
				check(project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,"native dimension reload changed project or schematic");
				check(project_load(scope,StringType(project),true),"native dimension second reopen failed");if(fixture.direct)finishDeferred(save_id_find(resSave).ToInt());update();draw("second-warm");
				check(meshSnapshot()==geometry&&draw("second")==image&&project_save(scope)&&read(project)==canonical&&read(source)==sourceBytes,"native dimension second reopen changed scene or bytes");
				for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native dimension source world modified");
				
			std::fprintf(stderr,"GRASS_ALIAS_LIFECYCLE case=%s coordinates=1 geometry=1 pixels=1 history=1 full_json=1 second_bytes=1 source=1\n",qPrintable(fixture.label));std::fflush(stderr);
		}
		std::fprintf(stderr,"GRASS_ALIAS_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
		check(allExact,"native historical grass block lost");
		std::fprintf(stderr,"native historical short grass import and exact roundtrip passed\n");std::fflush(stderr);
	}

	static bool RunNativeGrassAliasTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_GRASS_ALIAS_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native grass alias startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeGrassAlias(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native grass alias failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native grass alias failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativePathFilter(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QTemporaryDir directory(QDir::tempPath()+QString("/path-filter-XXXXXX"));
		check(directory.isValid(),"native dimension fixture directory missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_PATH_FILTER")==1)directory.setAutoRemove(false);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native dimension source read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native dimension directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native dimension source write failed");};
		QMap<QString,QByteArray> sources;
		auto remember=[&](const QString& path){sources[path]=read(path);};

		const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
		check(assets,"native path filter assets missing");
		auto* path=Builder::mcBlockIdObjMap.value("dirt_path");
		check(path&&Builder::mcBlockIdObjMap.value("grass_path")==path&&Preview::mcBlockIdStyleIndexMap.contains("grass_path")&&
			Preview::mcBlockIdStyleIndexMap.value("grass_path")==Preview::mcBlockIdStyleIndexMap.value("dirt_path"),"native path alias mapping missing");
		bool authoredNew=false,authoredOld=false;
		for(IntType i=0;i<path->mc_ids.Size();++i){authoredNew|=path->mc_ids.Value(i)=="dirt_path";authoredOld|=path->mc_ids.Value(i)=="grass_path";}
		check(authoredNew&&!authoredOld,"native path alias authored ids do not establish baseline");
		const IntType pathIndex=ds_list_find_index(assets->block_list,path->id);
		check(pathIndex>=0,"native path filter selection missing");
		const VarType oldList=global::_app->setting_world_filter_list,oldEnabled=global::_app->setting_world_filter_enabled,oldMode=global::_app->setting_world_filter_mode,oldRoot=global::_app->world_import_world_root;
		const IntType selected=ds_list_create();ds_list_add({selected,pathIndex});global::_app->setting_world_filter_list=selected;
		std::fprintf(stderr,"PATH_FILTER_MAPPING current=1 old=1 authored_current=1 authored_old=0\n");std::fflush(stderr);
		auto blockIndex=[](int x,int y,int z,int plant){return y==64?1:((y==65&&x==3&&z==4)?plant:0);};
		auto makeWorld=[&](const QString& folder,const QByteArray& plant,int version){
			auto name=[](QDataStream& out,const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](QDataStream& out,quint8 type,const QByteArray& field){out<<type;name(out,field);};
			auto integer=[&](QDataStream& out,const QByteArray& field,int value){tag(out,3,field);out<<qint32(value);};
			auto string=[&](QDataStream& out,const QByteArray& field,const QByteArray& value){tag(out,8,field);name(out,value);};
			QByteArray level;QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			tag(out,10,"");tag(out,10,"Data");string(out,"LevelName","native path filter");integer(out,"version",19133);integer(out,"DataVersion",version);
			integer(out,"SpawnX",8);integer(out,"SpawnY",64);integer(out,"SpawnZ",8);out<<quint8(0)<<quint8(0);
			const QString levelFile=QDir(folder).filePath("level.dat");
			check(QDir().mkpath(folder)&&Gzip::Compress(level,levelFile),"native grass level write failed");remember(levelFile);
			QByteArray data;QDataStream chunk(&data,QIODevice::WriteOnly);chunk.setByteOrder(QDataStream::BigEndian);
			const bool legacy=version<2975;tag(chunk,10,"");integer(chunk,"DataVersion",version);if(legacy)tag(chunk,10,"Level");integer(chunk,"xPos",0);integer(chunk,"zPos",0);if(!legacy)integer(chunk,"yPos",0);string(chunk,"Status","full");
			tag(chunk,9,legacy?"Sections":"sections");chunk<<quint8(10)<<qint32(1);tag(chunk,1,"Y");chunk<<qint8(4);
			if(!legacy)tag(chunk,10,"block_states");tag(chunk,9,legacy?"Palette":"palette");chunk<<quint8(10)<<qint32(plant.isEmpty()?2:3);
			for(const auto& id:QVector<QByteArray>{"minecraft:air","minecraft:grass_block"}){string(chunk,"Name",id);chunk<<quint8(0);}
			if(!plant.isEmpty()){string(chunk,"Name",plant);chunk<<quint8(0);}
			QVector<quint64> words(256,0);for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(blockIndex(x,y,z,plant.isEmpty()?0:2))<<(4*(i%16));}
			tag(chunk,12,legacy?"BlockStates":"data");chunk<<qint32(words.size());for(quint64 word:words)chunk<<word;
			if(!legacy){chunk<<quint8(0);tag(chunk,10,"biomes");tag(chunk,9,"palette");chunk<<quint8(8)<<qint32(1);name(chunk,"minecraft:plains");chunk<<quint8(0);}
			tag(chunk,7,"SkyLight");chunk<<qint32(2048);QByteArray light(2048,char(255));check(chunk.writeRawData(light.constData(),light.size())==light.size(),"native grass sky write failed");
			chunk<<quint8(0);tag(chunk,9,legacy?"TileEntities":"block_entities");chunk<<quint8(10)<<qint32(0);if(legacy){tag(chunk,9,"Entities");chunk<<quint8(10)<<qint32(0);chunk<<quint8(0);}chunk<<quint8(0);
			check(out.status()==QDataStream::Ok&&chunk.status()==QDataStream::Ok,"native grass world NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));
			const auto file=QDir(folder).filePath("region/r.0.0.mca");write(file,header+record);remember(file);return file;
		};

		bool allExact=true;
		for(const bool legacy:{false,true})
		{
			const QString label=legacy?"old":"current";
			const QByteArray id=legacy?"minecraft:grass_path":"minecraft:dirt_path";
			const int version=legacy?2586:2975;
			const auto world=directory.filePath(label+"-world"),file=makeWorld(world,id,version);
			check(World::AddSave(world),"native path world discovery failed");
			global::_app->world_import_world_root=StringType(world);
			for(int mode=0;mode<3;++mode)
			{
				global::_app->setting_world_filter_enabled=mode!=0;
				global::_app->setting_world_filter_mode=mode==2?e_block_filter_KEEP:e_block_filter_REMOVE;
				World::ApplyFilter();
				const bool expectedPath=mode!=1,expectedFloor=mode!=2;
				const auto key=legacy?StringType("grass_path"):StringType("dirt_path");
				const bool builder=Builder::filteredMcBlockIdObjMap.value(key)==path;
				const bool previewMap=Preview::filteredMcBlockIdStyleIndexMap.contains(key);
				bool previewPath=false,previewFloor=false;
				{
					Region preview(file,"overworld");preview.Load();
					check(preview.loadStatus==Region::LOADED&&preview.chunks[0]&&!preview.chunks[0]->error&&preview.generated[Region::FIRST],"native path preview failed");
					auto* section=preview.loadedSections[(4-CHUNK_SECTION_MIN)*REGION_SECTIONS_XZ];
					check(section,"native path preview section missing");
					previewPath=section->GetPreviewState({3,1,4},Region::FIRST).IsBlock();
					previewFloor=section->GetPreviewState({2,0,3},Region::FIRST).IsBlock();
				}
				const auto output=directory.filePath(label+"-"+QString::number(mode)+".schem");
				World::Open(QDir(QDir(world).filePath("region")),"overworld");
				check(World::regions.size()==1,"native path world region missing");
				World::ExportSchematic(WorldBox({2,64,3},{6,67,7}),output);World::Close();
				QByteArray raw;check(Gzip::Decompress(StringType(output),raw),"native path export gzip failed");
				NbtStream input(raw);input.stripNamespace=false;NbtCompound doc(input);auto* sch=doc.Compound("Schematic");
				check(sch->Short("Width")==4&&sch->Short("Height")==3&&sch->Short("Length")==4&&sch->Int("DataVersion")==version,"native path export dimensions/version changed");
				auto* blocks=sch->Compound("Blocks");auto* palette=blocks->Compound("Palette");
				const auto& data=blocks->ByteArray("Data");check(data.Size()==48,"native path export block count changed");
				const int air=palette->Int("minecraft:air");
				const StringType pathId(QString::fromUtf8(id));
				const int pathValue=palette->HasKey(pathId)?palette->Int(pathId):-1;
				const int floorValue=palette->HasKey("minecraft:grass_block")?palette->Int("minecraft:grass_block"):-1;
				const bool rawPath=uint8_t(data.Value(21))!=air;
				const bool rawFloor=uint8_t(data.Value(0))!=air;
				bool rawExact=true;
				for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
				{
					const int expected=y==64?(rawFloor?floorValue:air):((y==65&&x==3&&z==4&&rawPath)?pathValue:air);
					rawExact&=expected>=0&&uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==expected;
				}
				check(rawExact,"native path export spelling/coordinates changed");
				for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native path source world modified");
				const bool exact=builder==expectedPath&&previewMap==expectedPath&&previewPath==expectedPath&&rawPath==expectedPath&&previewFloor==expectedFloor&&rawFloor==expectedFloor;
				std::fprintf(stderr,"PATH_FILTER_CASE case=%s mode=%d builder=%d preview_map=%d preview_path=%d raw_path=%d preview_floor=%d raw_floor=%d coordinates=1 source=1 exact=%d\n",qPrintable(label),mode,int(builder),int(previewMap),int(previewPath),int(rawPath),int(previewFloor),int(rawFloor),int(exact));std::fflush(stderr);
				if(!legacy||mode==0)check(exact,"native path filter positive control failed");
				allExact&=exact;
			}
		}
		global::_app->setting_world_filter_list=oldList;global::_app->setting_world_filter_enabled=oldEnabled;global::_app->setting_world_filter_mode=oldMode;global::_app->world_import_world_root=oldRoot;
		ds_list_destroy(selected);World::ApplyFilter();
		std::fprintf(stderr,"PATH_FILTER_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
		check(allExact,"native historical grass path filter mismatch");
		std::fprintf(stderr,"native path filter exact passed\n");std::fflush(stderr);
	}

	static bool RunNativePathFilterTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_PATH_FILTER_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native path filter startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativePathFilter(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native path filter failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native path filter failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativeWaterFilter(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QTemporaryDir directory(QDir::tempPath()+QString("/water-filter-XXXXXX"));
		check(directory.isValid(),"native dimension fixture directory missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_WATER_FILTER")==1)directory.setAutoRemove(false);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native dimension source read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native dimension directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native dimension source write failed");};
		QMap<QString,QByteArray> sources;
		auto remember=[&](const QString& path){sources[path]=read(path);};

		const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
		check(assets,"native water filter assets missing");
		auto* slab=Builder::mcBlockIdObjMap.value("oak_slab");
		auto* water=Builder::mcBlockIdObjMap.value("water");
		check(slab&&water&&Preview::mcBlockIdStyleIndexMap.value("oak_slab")>0&&Preview::mcBlockIdStyleIndexMap.value("water")>0,"native wet slab/water assets missing");
		const IntType slabIndex=ds_list_find_index(assets->block_list,slab->id),waterIndex=ds_list_find_index(assets->block_list,water->id);
		check(slabIndex>=0&&waterIndex>=0,"native water filter selection missing");
		const VarType oldList=global::_app->setting_world_filter_list,oldEnabled=global::_app->setting_world_filter_enabled,oldMode=global::_app->setting_world_filter_mode,oldRoot=global::_app->world_import_world_root;
		const IntType selected=ds_list_create();global::_app->setting_world_filter_list=selected;
		auto blockIndex=[](int x,int y,int z){return y==64?1:((y==65&&z==4&&x>=2&&x<=4)?x:0);};
		auto makeWorld=[&](const QString& folder,int version){
			auto name=[](QDataStream& out,const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](QDataStream& out,quint8 type,const QByteArray& field){out<<type;name(out,field);};
			auto integer=[&](QDataStream& out,const QByteArray& field,int value){tag(out,3,field);out<<qint32(value);};
			auto string=[&](QDataStream& out,const QByteArray& field,const QByteArray& value){tag(out,8,field);name(out,value);};
			QByteArray level;QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			tag(out,10,"");tag(out,10,"Data");string(out,"LevelName","native water filter");integer(out,"version",19133);integer(out,"DataVersion",version);
			integer(out,"SpawnX",8);integer(out,"SpawnY",64);integer(out,"SpawnZ",8);out<<quint8(0)<<quint8(0);
			const QString levelFile=QDir(folder).filePath("level.dat");
			check(QDir().mkpath(folder)&&Gzip::Compress(level,levelFile),"native water level write failed");remember(levelFile);
			QByteArray data;QDataStream chunk(&data,QIODevice::WriteOnly);chunk.setByteOrder(QDataStream::BigEndian);
			tag(chunk,10,"");integer(chunk,"DataVersion",version);integer(chunk,"xPos",0);integer(chunk,"zPos",0);integer(chunk,"yPos",0);string(chunk,"Status","full");
			tag(chunk,9,"sections");chunk<<quint8(10)<<qint32(1);tag(chunk,1,"Y");chunk<<qint8(4);
			tag(chunk,10,"block_states");tag(chunk,9,"palette");chunk<<quint8(10)<<qint32(5);
			for(const auto& id:QVector<QByteArray>{"minecraft:air","minecraft:stone"}){string(chunk,"Name",id);chunk<<quint8(0);}
			for(const bool wet:{true,false}){string(chunk,"Name","minecraft:oak_slab");tag(chunk,10,"Properties");string(chunk,"type","bottom");string(chunk,"waterlogged",wet?"true":"false");chunk<<quint8(0)<<quint8(0);}
			string(chunk,"Name","minecraft:water");tag(chunk,10,"Properties");string(chunk,"level","0");chunk<<quint8(0)<<quint8(0);
			QVector<quint64> words(256,0);for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(blockIndex(x,y,z))<<(4*(i%16));}
			tag(chunk,12,"data");chunk<<qint32(words.size());for(quint64 word:words)chunk<<word;
			chunk<<quint8(0);tag(chunk,10,"biomes");tag(chunk,9,"palette");chunk<<quint8(8)<<qint32(1);name(chunk,"minecraft:plains");chunk<<quint8(0);
			tag(chunk,7,"SkyLight");chunk<<qint32(2048);QByteArray light(2048,char(255));check(chunk.writeRawData(light.constData(),light.size())==light.size(),"native water sky write failed");
			chunk<<quint8(0);tag(chunk,9,"block_entities");chunk<<quint8(10)<<qint32(0);chunk<<quint8(0);
			check(out.status()==QDataStream::Ok&&chunk.status()==QDataStream::Ok,"native water world NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));
			const auto file=QDir(folder).filePath("region/r.0.0.mca");write(file,header+record);remember(file);return file;
		};

		const int version=2975;
		const auto world=directory.filePath("world"),file=makeWorld(world,version);
		check(World::AddSave(world),"native water world discovery failed");
		global::_app->world_import_world_root=StringType(world);
		bool allExact=true;
		struct Fixture{const char* label;bool enabled,keep,selectSlab,selectWater,expectedSlab,expectedWater,expectedFloor;};
		const QVector<Fixture> fixtures{{"all",false,false,false,false,true,true,true},{"remove-slab",true,false,true,false,false,true,true},
			{"keep-water",true,true,false,true,false,true,false},{"remove-water",true,false,false,true,true,false,true},
			{"keep-slab",true,true,true,false,true,false,false},{"keep-both",true,true,true,true,true,true,false}};
		for(const auto& fixture:fixtures)
		{
			ds_list_clear(selected);
			if(fixture.selectSlab)ds_list_add({selected,slabIndex});if(fixture.selectWater)ds_list_add({selected,waterIndex});
			global::_app->setting_world_filter_enabled=fixture.enabled;global::_app->setting_world_filter_mode=fixture.keep?e_block_filter_KEEP:e_block_filter_REMOVE;
			World::ApplyFilter();
			const bool expectWet=fixture.expectedSlab&&fixture.expectedWater;
			check((Builder::filteredMcBlockIdObjMap.value("oak_slab")==slab)==fixture.expectedSlab&&
				(Builder::filteredMcBlockIdObjMap.value("water")==water)==fixture.expectedWater&&World::waterRemoved==!fixture.expectedWater,"native water filter map differs");
			bool wetBlock=false,wetWater=false,dryBlock=false,dryWater=false,waterBlock=false,floor=false;
			{
				Region preview(file,"overworld");preview.Load();
				check(preview.loadStatus==Region::LOADED&&preview.chunks[0]&&!preview.chunks[0]->error&&preview.generated[Region::FIRST],"native water preview failed");
				auto* section=preview.loadedSections[(4-CHUNK_SECTION_MIN)*REGION_SECTIONS_XZ];check(section,"native water preview section missing");
				const auto wet=section->GetPreviewState({2,1,4},Region::FIRST),dry=section->GetPreviewState({3,1,4},Region::FIRST),water=section->GetPreviewState({4,1,4},Region::FIRST);
				wetBlock=wet.IsBlock();wetWater=wet.IsWaterlogged();dryBlock=dry.IsBlock();dryWater=dry.IsWaterlogged();
				waterBlock=water.IsBlock();floor=section->GetPreviewState({2,0,3},Region::FIRST).IsBlock();
			}
			const auto output=directory.filePath(QString(fixture.label)+".schem");
			World::Open(QDir(QDir(world).filePath("region")),"overworld");check(World::regions.size()==1,"native water region missing");
			World::ExportSchematic(WorldBox({2,64,3},{6,67,7}),output);World::Close();
			QByteArray raw;check(Gzip::Decompress(StringType(output),raw),"native water export gzip failed");
			NbtStream input(raw);input.stripNamespace=false;NbtCompound doc(input);auto* sch=doc.Compound("Schematic");
			check(sch->Short("Width")==4&&sch->Short("Height")==3&&sch->Short("Length")==4&&sch->Int("DataVersion")==version,"native water export dimensions/version changed");
			auto* blocks=sch->Compound("Blocks");auto* palette=blocks->Compound("Palette");const auto& data=blocks->ByteArray("Data");
			check(data.Size()==48,"native water export block count changed");
			const QString slabDry="minecraft:oak_slab[type=bottom,waterlogged=false]",slabWet="minecraft:oak_slab[type=bottom,waterlogged=true]";
			const QString air="minecraft:air";
			for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
			{
				QString expected=air;
				if(y==64&&fixture.expectedFloor)expected="minecraft:stone";
				else if(y==65&&z==4)
				{
					if(x==2&&fixture.expectedSlab)expected=expectWet?slabWet:slabDry;
					else if(x==3&&fixture.expectedSlab)expected=slabDry;
					else if(x==4&&fixture.expectedWater)expected="minecraft:water[level=0]";
				}
				check(palette->HasKey(StringType(expected))&&uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==palette->Int(StringType(expected)),"native water raw export differs");
			}
			for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native water source world modified");
			const bool exact=wetWater==expectWet;
			check(wetBlock==fixture.expectedSlab&&dryBlock==fixture.expectedSlab&&!dryWater&&waterBlock==fixture.expectedWater&&floor==fixture.expectedFloor,"native water preview positive control differs");
			std::fprintf(stderr,"WATER_FILTER_CASE case=%s wet_block=%d wet_water=%d dry_block=%d dry_water=%d water_block=%d floor=%d raw=1 coordinates=1 source=1 exact=%d\n",fixture.label,int(wetBlock),int(wetWater),int(dryBlock),int(dryWater),int(waterBlock),int(floor),int(exact));std::fflush(stderr);
			if(fixture.expectedSlab||!fixture.expectedWater)check(exact,"native water positive control failed");
			allExact&=exact;
		}
		global::_app->setting_world_filter_list=oldList;global::_app->setting_world_filter_enabled=oldEnabled;global::_app->setting_world_filter_mode=oldMode;global::_app->world_import_world_root=oldRoot;
		ds_list_destroy(selected);World::ApplyFilter();
		std::fprintf(stderr,"WATER_FILTER_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
		check(allExact,"native filtered slab preview retained water");
		std::fprintf(stderr,"native water filter exact passed\n");std::fflush(stderr);
	}

	static bool RunNativeWaterFilterTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_WATER_FILTER_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native water filter startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeWaterFilter(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native water filter failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native water filter failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativeFilterVersion(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		const QString phase=qEnvironmentVariable("MINEIMATOR_NATIVE_FILTER_VERSION_PHASE"),base=qEnvironmentVariable("MINEIMATOR_NATIVE_FILTER_VERSION_ROOT");
		check((phase=="old"||phase=="new")&&QDir(base).exists(),"native version filter invalid phase/root");
		const QString expectedVersion=phase=="old"?"1.21.5":"26.4";
		check(global::_app->setting_minecraft_assets_version==StringType(expectedVersion),"native version filter actual asset version mismatch");
		auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
		check(assets,"native version filter assets missing");
		auto* gold=Builder::mcBlockIdObjMap.value("gold_block");auto* mushroom=Builder::mcBlockIdObjMap.value("red_mushroom");
		check(gold&&mushroom&&gold!=mushroom,"native version filter blocks missing");
		const IntType goldIndex=ds_list_find_index(assets->block_list,gold->id),mushroomIndex=ds_list_find_index(assets->block_list,mushroom->id);
		check(goldIndex>=0&&mushroomIndex>=0&&goldIndex!=mushroomIndex,"native version filter block list indices missing");
		std::fprintf(stderr,"FILTER_VERSION_ASSETS phase=%s version=%s gold=%lld mushroom=%lld\n",qPrintable(phase),qPrintable(expectedVersion),(long long)goldIndex,(long long)mushroomIndex);std::fflush(stderr);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native version source read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native version directory missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native version source write failed");};
		QMap<QString,QByteArray> sources;auto remember=[&](const QString& path){sources[path]=read(path);};
		const QString folder=QDir(base).filePath("project"),source=QDir(folder).filePath("selection.schem"),project=QDir(folder).filePath("selection.miproject");
		check(QDir().mkpath(folder),"native version project folder failed");
		auto blockIndex=[](int x,int y,int z){return y==64?1:((y==65&&z==4&&x>=2&&x<=3)?x:0);};
		auto makeWorld=[&](const QString& folder,int version){
			auto name=[](QDataStream& out,const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](QDataStream& out,quint8 type,const QByteArray& field){out<<type;name(out,field);};
			auto integer=[&](QDataStream& out,const QByteArray& field,int value){tag(out,3,field);out<<qint32(value);};
			auto string=[&](QDataStream& out,const QByteArray& field,const QByteArray& value){tag(out,8,field);name(out,value);};
			QByteArray level;QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			tag(out,10,"");tag(out,10,"Data");string(out,"LevelName","native version filter filter");integer(out,"version",19133);integer(out,"DataVersion",version);
			integer(out,"SpawnX",8);integer(out,"SpawnY",64);integer(out,"SpawnZ",8);out<<quint8(0)<<quint8(0);
			const QString levelFile=QDir(folder).filePath("level.dat");
			check(QDir().mkpath(folder)&&Gzip::Compress(level,levelFile),"native version filter level write failed");remember(levelFile);
			QByteArray data;QDataStream chunk(&data,QIODevice::WriteOnly);chunk.setByteOrder(QDataStream::BigEndian);
			tag(chunk,10,"");integer(chunk,"DataVersion",version);integer(chunk,"xPos",0);integer(chunk,"zPos",0);integer(chunk,"yPos",0);string(chunk,"Status","full");
			tag(chunk,9,"sections");chunk<<quint8(10)<<qint32(1);tag(chunk,1,"Y");chunk<<qint8(4);
			tag(chunk,10,"block_states");tag(chunk,9,"palette");chunk<<quint8(10)<<qint32(4);
			for(const auto& id:QVector<QByteArray>{"minecraft:air","minecraft:stone","minecraft:gold_block","minecraft:red_mushroom"}){string(chunk,"Name",id);chunk<<quint8(0);}
			QVector<quint64> words(256,0);for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(blockIndex(x,y,z))<<(4*(i%16));}
			tag(chunk,12,"data");chunk<<qint32(words.size());for(quint64 word:words)chunk<<word;
			chunk<<quint8(0);tag(chunk,10,"biomes");tag(chunk,9,"palette");chunk<<quint8(8)<<qint32(1);name(chunk,"minecraft:plains");chunk<<quint8(0);
			tag(chunk,7,"SkyLight");chunk<<qint32(2048);QByteArray light(2048,char(255));check(chunk.writeRawData(light.constData(),light.size())==light.size(),"native version filter sky write failed");
			chunk<<quint8(0);tag(chunk,9,"block_entities");chunk<<quint8(10)<<qint32(0);chunk<<quint8(0);
			check(out.status()==QDataStream::Ok&&chunk.status()==QDataStream::Ok,"native version filter world NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));
			const auto file=QDir(folder).filePath("region/r.0.0.mca");write(file,header+record);remember(file);return file;
		};


		if(phase=="old")
		{
			const auto world=QDir(base).filePath("world");makeWorld(world,2975);
			World::ExportLocalSchematic(world,"overworld",WorldBox({2,64,3},{6,67,7}),source);
		}
		const auto sourceBytes=read(source);
		QByteArray raw;check(Gzip::Decompress(StringType(source),raw),"native version source gzip failed");
		NbtStream input(raw);input.stripNamespace=false;NbtCompound doc(input);auto* sch=doc.Compound("Schematic");
		check(sch->Short("Width")==4&&sch->Short("Height")==3&&sch->Short("Length")==4&&sch->Int("DataVersion")==2975,"native version source dimensions/version differ");
		auto* blocks=sch->Compound("Blocks");auto* palette=blocks->Compound("Palette");const auto& data=blocks->ByteArray("Data");
		check(data.Size()==48&&palette->value.size()==4,"native version source palette invalid");
		for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
		{
			const StringType name=y==64?"minecraft:stone":((y==65&&z==4&&x==2)?"minecraft:gold_block":((y==65&&z==4&&x==3)?"minecraft:red_mushroom":"minecraft:air"));
			check(uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==palette->Int(name),"native version raw source block differs");
		}
		obj_resource* res=nullptr;obj_timeline* root=nullptr;
		QByteArray saved;
		if(phase=="old")
		{
			global::_app->project_folder=StringType(folder);global::_app->project_file=StringType(project);global::_app->project_name=StringType("version selection");
			res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));check(res,"native version scenery resource missing");
			res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;res_load(ScopeAny(res->id));project_reset_loaded(scope);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);check(bench,"native version bench missing");
			const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,replace=global::_app->setting_scenery_replace_ground;
			const auto before=Object::GetAll(ID_obj_timeline);
			bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
			for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
				if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
		}
		else
		{
			saved=read(project);check(project_load(scope,StringType(project),true),"native version project reopen failed");
			for(IntType id:Object::GetAll(ID_obj_resource))if(auto* row=ObjTypeOpt(obj_resource,id);row&&row->type==e_res_type_SCHEMATIC){check(!res,"native version duplicate resource");res=row;}
			for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY){check(!root,"native version duplicate root");root=row;}
		}
		check(res&&res->ready&&res->block_meshes.Size()>0&&root,"native version scenery missing");
		const VarType rootSave=root->save_id,resSave=res->save_id;
		auto lookup=[&]{auto* row=ObjTypeOpt(obj_timeline,save_id_find(rootSave).ToInt());check(row,"native version scenery identity missing");return row;};
		auto resource=[&]{auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native version resource identity missing");return row;};
				auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;tl_update_matrix(scope);app_update_animate(scope,false,null_,true);};
				auto meshSnapshot=[&]{
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native version scenery vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native version scenery actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native version scenery mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native version scenery floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
					const VarType oldFrom=global::_app->cam_work_from,oldXY=global::_app->cam_work_angle_look_xy,oldZ=global::_app->cam_work_angle_look_z,
						oldRoll=global::_app->cam_work_roll,oldFov=global::_app->setting_work_camera_fov;
					VecType center=point3D_mul_matrix(point3D(32,32,24),lookup()->matrix),dir(0,1,0),from=center-dir*112;
					int angle=-1;for(int test:{0,90,180,270})if(std::abs(lengthdir_x(1.0,test+180)-dir.Real(X_))<.001&&std::abs(lengthdir_y(1.0,test+180)-dir.Real(Y_))<.001)angle=test;
					check(angle>=0,"native version filter camera direction missing");
					global::_app->cam_work_from=point3D(from.Real(X_),from.Real(Y_),from.Real(Z_));global::_app->cam_work_angle_look_xy=angle;
					global::_app->cam_work_angle_look_z=0;global::_app->cam_work_roll=0;global::_app->setting_work_camera_fov=45;
					const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;const IntType oldView=global::render_view_current;
					global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
					global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
					app_update_cameras(e_renderer_STANDARD,false);const IntType surf=surface_require(null_,320,180);render_start(scope,surf,null_,StringType("image"),320,180);
					const VecType actualFrom=point3D(global::cam_from.Value(X_),global::cam_from.Value(Y_),global::cam_from.Value(Z_));
					const VecType actualTo=point3D(global::cam_to.Value(X_),global::cam_to.Value(Y_),global::cam_to.Value(Z_));
					check((actualFrom-from).GetLength()<.001&&(actualTo-actualFrom-dir).GetLength()<.001,"native version filter actual camera transform differs");
					render_high(scope);const IntType rendered=render_done();const QString png=QDir(folder).filePath(label+".png");
					check(surface_save(rendered,StringType(png)),"native version filter render save failed");surface_free(rendered);
					QImage image(png);check(image.size()==QSize(320,180),"native version filter render dimensions differ");
					global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
					global::_app->cam_work_from=oldFrom;global::_app->cam_work_angle_look_xy=oldXY;global::_app->cam_work_angle_look_z=oldZ;global::_app->cam_work_roll=oldRoll;global::_app->setting_work_camera_fov=oldFov;
					return image.convertToFormat(QImage::Format_RGBA8888);
				};

		auto applyFilter=[&](bool enabled,const ArrType& selection){
			auto* r=resource();global::res_edit=r->id;
			action_res_block_settings(scope,r->scenery_tl_all_types,r->scenery_tl_types,r->scenery_integrity,r->scenery_palette,r->scenery_randomize,enabled,e_block_filter_REMOVE,selection);
			check(resource()==r&&!load_active(),"native version filter resource reload failed");update();
		};
		auto filter=[&](bool enabled,IntType index){applyFilter(enabled,ArrType::From({index}));};
		auto filterFields=[&](const QByteArray& bytes){
			QJsonParseError error;const auto d=QJsonDocument::fromJson(bytes,&error);check(error.error==QJsonParseError::NoError&&d.isObject(),"native version project JSON invalid");
			int found=0;QJsonObject fields;
			std::function<void(const QJsonValue&)> visit=[&](const QJsonValue& v){
				if(v.isObject()){const auto object=v.toObject();if(object.contains("scenery_filter_array")){fields=object;++found;}for(auto it=object.constBegin();it!=object.constEnd();++it)visit(it.value());}
				else if(v.isArray())for(const auto& entry:v.toArray())visit(entry);
			};visit(d.object());check(found==1,"native version saved filter missing");return fields;
		};
		auto rawFilter=[&](const QByteArray& bytes){
			const auto array=filterFields(bytes).value("scenery_filter_array").toArray();
			check(array.size()==1&&array.at(0).isDouble(),"native version saved filter id invalid");return array.at(0).toInt(-1);
		};
		auto names=[&](const QByteArray& bytes){return filterFields(bytes).value("scenery_filter_names").toArray();};
		auto variant=[&](const QByteArray& original,const QJsonValue& replacement){
			const auto d=QJsonDocument::fromJson(original);int changed=0;
			std::function<QJsonValue(const QJsonValue&)> visit=[&](const QJsonValue& v)->QJsonValue{
				if(v.isObject()){auto object=v.toObject();if(object.contains("scenery_filter_array")){if(replacement.isUndefined())object.remove("scenery_filter_names");else object.insert("scenery_filter_names",replacement);++changed;}
					for(auto it=object.begin();it!=object.end();++it)it.value()=visit(it.value());return object;}
				if(v.isArray()){QJsonArray array;for(const auto& entry:v.toArray())array.append(visit(entry));return array;}return v;
			};const auto result=visit(d.object()).toObject();check(changed==1,"native version variant filter missing");return QJsonDocument(result).toJson();
		};
		update();draw(phase+"-warm");const auto initialImage=draw(phase+"-initial");const auto initialGeometry=meshSnapshot();
		check(draw(phase+"-repeat")==initialImage,"native version repeated render differs");
		if(phase=="old")
		{
			check(!block_get_filtered(res->id,gold->id)&&!block_get_filtered(res->id,mushroom->id),"native version all control differs");
			filter(true,goldIndex);const auto filteredImage=draw("old-filtered");const auto filteredGeometry=meshSnapshot();
			check(block_get_filtered(res->id,gold->id)&&!block_get_filtered(res->id,mushroom->id)&&filteredImage!=initialImage&&filteredGeometry!=initialGeometry,"native old filter positive missing");
			history_clear(scope);check(project_save(scope),"native old project save failed");saved=read(project);
			check(rawFilter(saved)==goldIndex&&names(saved)==QJsonArray{QString("gold_block")}&&read(source)==sourceBytes,"native old saved filter/source differs");
			check(project_load(scope,StringType(project),true),"native old same-version reopen failed");update();draw("old-reopen-warm");
			check(block_get_filtered(resource()->id,gold->id)&&!block_get_filtered(resource()->id,mushroom->id)&&meshSnapshot()==filteredGeometry&&draw("old-reopen")==filteredImage,"native old same-version reopen differs");
			std::fprintf(stderr,"FILTER_VERSION_OLD selected_gold=1 selected_mushroom=0 geometry=1 pixels=1 same_version=1 raw_id=%lld names=1 source=1\n",(long long)goldIndex);std::fflush(stderr);
		}
		else
		{
			const IntType oldIndex=rawFilter(saved);
			check(oldIndex!=goldIndex&&oldIndex==mushroomIndex,"native version index shift positive missing");
			const bool loadedGold=block_get_filtered(res->id,gold->id),loadedMushroom=block_get_filtered(res->id,mushroom->id);
			filter(true,goldIndex);const auto correctedImage=draw("new-corrected");const auto correctedGeometry=meshSnapshot();
			check(block_get_filtered(resource()->id,gold->id)&&!block_get_filtered(resource()->id,mushroom->id),"native new explicit filter positive missing");
			filter(false,goldIndex);const auto allImage=draw("new-all");const auto allGeometry=meshSnapshot();
			check(!block_get_filtered(resource()->id,gold->id)&&!block_get_filtered(resource()->id,mushroom->id)&&allImage!=correctedImage&&allGeometry!=correctedGeometry,"native new all control differs");
			check(read(project)==saved&&read(source)==sourceBytes,"native new original project/source changed");
			const bool exact=loadedGold&&!loadedMushroom&&initialImage==correctedImage&&initialGeometry==correctedGeometry;
			std::fprintf(stderr,"FILTER_VERSION_NEW old_index=%lld current_gold=%lld current_mushroom=%lld loaded_gold=%d loaded_mushroom=%d geometry=%d pixels=%d raw_project=1 source=1 exact=%d\n",(long long)oldIndex,(long long)goldIndex,(long long)mushroomIndex,int(loadedGold),int(loadedMushroom),int(initialGeometry==correctedGeometry),int(initialImage==correctedImage),int(exact));std::fflush(stderr);
			check(exact,"native saved scenery filter changed block identity");
			const auto legacyProject=QDir(folder).filePath("legacy.miproject");
			write(legacyProject,variant(saved,QJsonValue(QJsonValue::Undefined)));
			check(project_load(scope,StringType(legacyProject),true),"native legacy filter reopen failed");update();draw("legacy-warm");
			check(!block_get_filtered(resource()->id,gold->id)&&block_get_filtered(resource()->id,mushroom->id)&&meshSnapshot()!=correctedGeometry&&draw("legacy")!=correctedImage,"native legacy numeric fallback changed");
			std::fprintf(stderr,"FILTER_VERSION_LEGACY numeric=1 geometry=1 pixels=1\n");std::fflush(stderr);
			const QString unavailable="native_unavailable_filter_block";
			const auto missingProject=QDir(folder).filePath("missing.miproject");
			write(missingProject,variant(saved,QJsonArray{unavailable}));
			check(project_load(scope,StringType(missingProject),true),"native missing filter reopen failed");update();draw("missing-warm");
			check(!block_get_filtered(resource()->id,gold->id)&&!block_get_filtered(resource()->id,mushroom->id)&&resource()->scenery_filter_array.Size()==1&&resource()->scenery_filter_array.Value(0)==StringType(unavailable)&&meshSnapshot()==allGeometry&&draw("missing")==allImage,"native missing filter did not fail closed");
			check(project_save(scope),"native missing filter save failed");
			check(filterFields(read(missingProject)).value("scenery_filter_array").toArray().isEmpty()&&names(read(missingProject))==QJsonArray{unavailable},"native missing filter intent lost");
			check(project_load(scope,StringType(missingProject),true),"native missing filter second reopen failed");update();draw("missing-second-warm");
			check(resource()->scenery_filter_array.Size()==1&&resource()->scenery_filter_array.Value(0)==StringType(unavailable)&&meshSnapshot()==allGeometry&&draw("missing-second")==allImage,"native missing filter second reopen changed");
			applyFilter(false,array_copy_1d(resource()->scenery_filter_array));
			check(!resource()->scenery_filter_enabled&&project_save(scope)&&names(read(missingProject))==QJsonArray{unavailable},"native disabled filter missing intent lost");
			history_clear(scope);applyFilter(false,ArrType());check(resource()->scenery_filter_array.Size()==0,"native explicit filter clear failed");
			action_toolbar_undo(scope);check(resource()->scenery_filter_array.Size()==1&&resource()->scenery_filter_array.Value(0)==StringType(unavailable),"native missing name undo lost intent");
			action_toolbar_redo(scope);check(resource()->scenery_filter_array.Size()==0&&project_save(scope)&&!filterFields(read(missingProject)).contains("scenery_filter_names"),"native explicit clear or redo failed");
			std::fprintf(stderr,"FILTER_VERSION_MISSING fail_closed=1 names=1 second_reopen=1 disable=1 clear=1 history=1 geometry=1 pixels=1\n");std::fflush(stderr);
			const auto mixedProject=QDir(folder).filePath("mixed.miproject");
			write(mixedProject,variant(saved,QJsonArray{QString("gold_block"),unavailable}));
			check(project_load(scope,StringType(mixedProject),true),"native mixed filter reopen failed");update();draw("mixed-warm");
			check(block_get_filtered(resource()->id,gold->id)&&!block_get_filtered(resource()->id,mushroom->id)&&resource()->scenery_filter_array.Size()==2&&resource()->scenery_filter_array.Value(0)==goldIndex&&resource()->scenery_filter_array.Value(1)==StringType(unavailable)&&meshSnapshot()==correctedGeometry&&draw("mixed")==correctedImage,"native mixed filter identity changed");
			check(project_save(scope)&&rawFilter(read(mixedProject))==goldIndex&&names(read(mixedProject))==QJsonArray{QString("gold_block"),unavailable},"native mixed filter names lost");
			check(project_load(scope,StringType(mixedProject),true),"native mixed filter second reopen failed");update();draw("mixed-second-warm");
			check(resource()->scenery_filter_array.Size()==2&&resource()->scenery_filter_array.Value(1)==StringType(unavailable)&&meshSnapshot()==correctedGeometry&&draw("mixed-second")==correctedImage&&read(project)==saved&&read(source)==sourceBytes,"native mixed second reopen/source changed");
			std::fprintf(stderr,"FILTER_VERSION_MIXED names=1 raw_id=1 geometry=1 pixels=1 second_reopen=1 source=1\n");std::fflush(stderr);
			const auto probeSource=QDir(folder).filePath("cache-probe.schem"),probeCache=probeSource+".meshcache";
			check(!QFileInfo(probeCache).exists(),"native cache probe unexpectedly exists");write(probeSource,sourceBytes);
			res_save_block_cache(Scope<obj_resource>(resource()),StringType(probeCache));
			QElapsedTimer cacheWait;cacheWait.start();
			while(!QFileInfo(probeCache).isFile()&&cacheWait.elapsed()<10000)QThread::msleep(5);
			QByteArray cacheRaw;check(Zstd::Decompress(probeCache,cacheRaw),"native cache probe missing");
			QDataStream cacheHeader(&cacheRaw,QIODevice::ReadOnly);uchar cacheFormat=0;quint16 assetBytes=0;quint64 packHash=0;
			cacheHeader>>cacheFormat>>assetBytes;check(cacheFormat==5&&assetBytes&&cacheHeader.skipRawData(assetBytes)==assetBytes,"native cache format identity missing");
			cacheHeader>>packHash;const int settingsOffset=int(cacheHeader.device()->pos());quint32 settingsBytes=0;cacheHeader>>settingsBytes;
			check(settingsBytes>0&&settingsBytes<quint32(cacheRaw.size())&&cacheHeader.skipRawData(int(settingsBytes))==int(settingsBytes),"native cache settings identity missing");
			const int digestOffset=int(cacheHeader.device()->pos());quint8 digestBytes=0;cacheHeader>>digestBytes;
			QByteArray sourceDigest(digestBytes,'\0');
			check(digestBytes==32&&cacheHeader.readRawData(sourceDigest.data(),digestBytes)==digestBytes&&sourceDigest==Gzip::Digest(probeSource)&&sourceDigest==resource()->scenery_source_digest,"native cache source digest missing");
			auto* cached=resource();const auto cacheGeometry=meshSnapshot();
			auto reject=[&]{check(!res_load_block_cache(Scope<obj_resource>(cached),StringType(probeCache),true)&&meshSnapshot()==cacheGeometry,"native cache accepted differing settings or changed mesh");};
			const auto enabled=cached->scenery_filter_enabled,mode=cached->scenery_filter_mode,integrity=cached->scenery_integrity,paletteSetting=cached->scenery_palette,
				randomize=cached->scenery_randomize,skins=cached->scenery_download_skins,allTypes=cached->scenery_tl_all_types;
			const ArrType selected=array_copy_1d(cached->scenery_filter_array),selectedTypes=array_copy_1d(cached->scenery_tl_types);
			cached->scenery_filter_enabled=false;reject();cached->scenery_filter_enabled=enabled;
			cached->scenery_filter_mode=e_block_filter_KEEP;reject();cached->scenery_filter_mode=mode;
			cached->scenery_filter_array=ArrType::From({mushroomIndex});reject();cached->scenery_filter_array=selected;
			cached->scenery_integrity=.5;reject();cached->scenery_integrity=integrity;
			cached->scenery_palette=paletteSetting.ToInt()+1;reject();cached->scenery_palette=paletteSetting;
			cached->scenery_randomize=!(randomize>0);reject();cached->scenery_randomize=randomize;
			cached->scenery_download_skins=!(skins>0);reject();cached->scenery_download_skins=skins;
			cached->scenery_tl_all_types=false;cached->scenery_tl_types=ArrType::From({StringType("sign")});reject();cached->scenery_tl_all_types=allTypes;cached->scenery_tl_types=selectedTypes;
			cached->scenery_filter_array=ArrType::From({goldIndex,goldIndex,StringType("different_unavailable")});
			check(res_load_block_cache(Scope<obj_resource>(cached),StringType(probeCache),true)&&meshSnapshot()==cacheGeometry,"native same effective settings cache did not hit");
			cached->scenery_filter_array=selected;res_load_scenery_filter_mask(ScopeAny(cached->id));update();
			check(draw("cache-keyed")==correctedImage,"native keyed cached pixels changed");
			QByteArray oldCache=cacheRaw.left(settingsOffset)+cacheRaw.mid(int(cacheHeader.device()->pos()));oldCache[0]=char(3);
			const auto legacySource=QDir(folder).filePath("cache-legacy-present.schem"),legacyCache=legacySource+".meshcache";write(legacySource,sourceBytes);Zstd::WriteCompressed(oldCache,legacyCache);
			check(QFileInfo(legacySource).isFile()&&!res_load_block_cache(Scope<obj_resource>(cached),StringType(legacyCache),true)&&meshSnapshot()==cacheGeometry,"native unkeyed source-backed cache accepted");
			const auto orphanSource=QDir(folder).filePath("cache-legacy-absent.schem"),orphanCache=orphanSource+".meshcache";
			check(!QFileInfo(orphanSource).exists(),"native orphan source unexpectedly exists");Zstd::WriteCompressed(oldCache,orphanCache);
			check(res_load_block_cache(Scope<obj_resource>(cached),StringType(orphanCache),QFileInfo(orphanSource).isFile())&&meshSnapshot()==cacheGeometry,"native absent-source legacy cache recovery failed");
			update();check(draw("cache-legacy-recovery")==correctedImage&&read(probeSource)==sourceBytes&&read(legacySource)==sourceBytes&&read(source)==sourceBytes&&read(project)==saved,"native legacy recovery pixels/source changed");
			QByteArray settingsOnly=cacheRaw.left(digestOffset)+cacheRaw.mid(int(cacheHeader.device()->pos()));settingsOnly[0]=char(4);
			const auto v4Source=QDir(folder).filePath("cache-settings-present.schem"),v4Cache=v4Source+".meshcache";write(v4Source,sourceBytes);Zstd::WriteCompressed(settingsOnly,v4Cache);
			check(!res_load_block_cache(Scope<obj_resource>(cached),StringType(v4Cache),true)&&meshSnapshot()==cacheGeometry,"native source-unkeyed v4 accepted");
			const auto orphanV4=QDir(folder).filePath("cache-settings-absent.schem.meshcache");check(!QFileInfo(QDir(folder).filePath("cache-settings-absent.schem")).exists(),"native v4 orphan source unexpectedly exists");Zstd::WriteCompressed(settingsOnly,orphanV4);
			check(res_load_block_cache(Scope<obj_resource>(cached),StringType(orphanV4),false)&&meshSnapshot()==cacheGeometry,"native absent-source v4 recovery failed");update();check(draw("cache-v4-recovery")==correctedImage,"native v4 recovery pixels changed");
			std::fprintf(stderr,"FILTER_VERSION_CACHE exact_hit=1 distinct=8 unkeyed_rejected=1 absent_source_recovery=1 geometry=1 pixels=1 source=1\n");std::fflush(stderr);
			std::fprintf(stderr,"FILTER_VERSION_CACHE_V4 unkeyed_rejected=1 absent_source_recovery=1 geometry=1 pixels=1\n");std::fflush(stderr);
		}
		for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native version source world modified");
		std::fprintf(stderr,"native filter version exact passed\n");std::fflush(stderr);
	}

	static bool RunNativeFilterVersionTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_FILTER_VERSION_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native filter version startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeFilterVersion(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native filter version failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native filter version failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativeCacheSource(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		QTemporaryDir directory(QDir::tempPath()+QString("/cache-source-XXXXXX"));
		check(directory.isValid(),"native source cache directory missing");
		if(qEnvironmentVariableIntValue("MINEIMATOR_RETAIN_CACHE_SOURCE")==1)directory.setAutoRemove(false);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native source cache read failed");return f.readAll();};
		auto write=[&](const QString& path,const QByteArray& bytes){check(QDir().mkpath(QFileInfo(path).absolutePath()),"native source cache folder missing");QFile f(path);check(f.open(QIODevice::WriteOnly|QIODevice::Truncate)&&f.write(bytes)==bytes.size(),"native source cache write failed");};
		QMap<QString,QByteArray> sources;auto remember=[&](const QString& path){sources[path]=read(path);};
		const QString folder=directory.filePath("project"),source=QDir(folder).filePath("selection.schem"),project=QDir(folder).filePath("selection.miproject"),cache=source+".meshcache";
		check(QDir().mkpath(folder),"native source cache project folder failed");
		auto blockIndex=[](int x,int y,int z,bool changed){return y==64?1:((y==65&&z==4&&x>=2&&x<=3)?(changed&&x==2?1:x):0);};
		auto makeWorld=[&](const QString& folder,int version,bool changed){
			auto name=[](QDataStream& out,const QByteArray& value){out<<quint16(value.size());if(!value.isEmpty())out.writeRawData(value.constData(),value.size());};
			auto tag=[&](QDataStream& out,quint8 type,const QByteArray& field){out<<type;name(out,field);};
			auto integer=[&](QDataStream& out,const QByteArray& field,int value){tag(out,3,field);out<<qint32(value);};
			auto string=[&](QDataStream& out,const QByteArray& field,const QByteArray& value){tag(out,8,field);name(out,value);};
			QByteArray level;QDataStream out(&level,QIODevice::WriteOnly);out.setByteOrder(QDataStream::BigEndian);
			tag(out,10,"");tag(out,10,"Data");string(out,"LevelName","native source cache filter");integer(out,"version",19133);integer(out,"DataVersion",version);
			integer(out,"SpawnX",8);integer(out,"SpawnY",64);integer(out,"SpawnZ",8);out<<quint8(0)<<quint8(0);
			const QString levelFile=QDir(folder).filePath("level.dat");
			check(QDir().mkpath(folder)&&Gzip::Compress(level,levelFile),"native source cache level write failed");remember(levelFile);
			QByteArray data;QDataStream chunk(&data,QIODevice::WriteOnly);chunk.setByteOrder(QDataStream::BigEndian);
			tag(chunk,10,"");integer(chunk,"DataVersion",version);integer(chunk,"xPos",0);integer(chunk,"zPos",0);integer(chunk,"yPos",0);string(chunk,"Status","full");
			tag(chunk,9,"sections");chunk<<quint8(10)<<qint32(1);tag(chunk,1,"Y");chunk<<qint8(4);
			tag(chunk,10,"block_states");tag(chunk,9,"palette");chunk<<quint8(10)<<qint32(4);
			for(const auto& id:QVector<QByteArray>{"minecraft:air","minecraft:stone","minecraft:gold_block","minecraft:red_mushroom"}){string(chunk,"Name",id);chunk<<quint8(0);}
			QVector<quint64> words(256,0);for(int y=64;y<80;++y)for(int z=0;z<16;++z)for(int x=0;x<16;++x){const int i=(y-64)*256+z*16+x;words[i/16]|=quint64(blockIndex(x,y,z,changed))<<(4*(i%16));}
			tag(chunk,12,"data");chunk<<qint32(words.size());for(quint64 word:words)chunk<<word;
			chunk<<quint8(0);tag(chunk,10,"biomes");tag(chunk,9,"palette");chunk<<quint8(8)<<qint32(1);name(chunk,"minecraft:plains");chunk<<quint8(0);
			tag(chunk,7,"SkyLight");chunk<<qint32(2048);QByteArray light(2048,char(255));check(chunk.writeRawData(light.constData(),light.size())==light.size(),"native source cache sky write failed");
			chunk<<quint8(0);tag(chunk,9,"block_entities");chunk<<quint8(10)<<qint32(0);chunk<<quint8(0);
			check(out.status()==QDataStream::Ok&&chunk.status()==QDataStream::Ok,"native source cache world NBT write failed");
			const auto compressed=qCompress(data,9).mid(4);const int sectors=(compressed.size()+5+4095)/4096;
			QByteArray header(8192,char(0));QDataStream locations(&header,QIODevice::ReadWrite);locations.setByteOrder(QDataStream::BigEndian);locations<<quint32((2<<8)|sectors);
			QByteArray record;QDataStream payload(&record,QIODevice::WriteOnly);payload.setByteOrder(QDataStream::BigEndian);payload<<quint32(compressed.size()+1)<<quint8(2);
			record.append(compressed);record.append(QByteArray(sectors*4096-record.size(),char(0)));
			const auto file=QDir(folder).filePath("region/r.0.0.mca");write(file,header+record);remember(file);return file;
		};



		QVector<QByteArray> rawVersions;
		for(bool changed:{false,true})
		{
			const auto world=directory.filePath(changed?"world-b":"world-a");makeWorld(world,2975,changed);
			const auto exported=directory.filePath(changed?"export-b.schem":"export-a.schem");
			World::ExportLocalSchematic(world,"overworld",WorldBox({2,64,3},{6,67,7}),exported);remember(exported);
			QByteArray raw;check(Gzip::Decompress(StringType(exported),raw),"native source cache exported gzip failed");
			NbtStream input(raw);input.stripNamespace=false;NbtCompound doc(input);auto* sch=doc.Compound("Schematic");
			check(sch->Short("Width")==4&&sch->Short("Height")==3&&sch->Short("Length")==4&&sch->Int("DataVersion")==2975,"native source cache dimensions/version differ");
			auto* blocks=sch->Compound("Blocks");auto* palette=blocks->Compound("Palette");const auto& data=blocks->ByteArray("Data");
			check(data.Size()==48&&palette->value.size()==4,"native source cache palette invalid");
			for(int y=64;y<67;++y)for(int z=3;z<7;++z)for(int x=2;x<6;++x)
			{
				const StringType id=y==64?"minecraft:stone":((y==65&&z==4&&x==2)?(changed?"minecraft:stone":"minecraft:gold_block"):((y==65&&z==4&&x==3)?"minecraft:red_mushroom":"minecraft:air"));
				check(uint8_t(data.Value((y-64)*16+(z-3)*4+x-2))==palette->Int(id),"native source cache raw block differs");
			}
			rawVersions.append(raw);
		}
		check(rawVersions[0]!=rawVersions[1]&&rawVersions[0].size()==rawVersions[1].size(),"native source cache raw length control failed");
		const auto replacement=directory.filePath("replacement.schem");
		Gzip::WriteCompressed(rawVersions[0],source,0);Gzip::WriteCompressed(rawVersions[1],replacement,0);remember(replacement);
		const auto bytesA=read(source),bytesB=read(replacement);check(bytesA!=bytesB&&bytesA.size()==bytesB.size(),"native source cache compressed length control failed");
		global::_app->project_folder=StringType(folder);global::_app->project_file=StringType(project);global::_app->project_name=StringType("source cache");
		auto* res=ObjTypeOpt(obj_resource,new_res(scope,StringType(source),e_res_type_SCHEMATIC));check(res,"native source cache resource missing");
		res->loaded=true;res->scenery_tl_set=true;res->scenery_tl_all_types=true;res_load(ScopeAny(res->id));project_reset_loaded(scope);
		check(res->ready&&res->block_meshes.Size()>0,"native source cache mesh missing");const VarType resSave=res->save_id;
		auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);check(bench,"native source cache bench missing");
		const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,replace=global::_app->setting_scenery_replace_ground;
		const auto before=Object::GetAll(ID_obj_timeline);
		bench->scenery=res->id;global::_app->bench_tab=e_bench_tab_SCHEMATIC;global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
		action_bench_create(scope,e_bench_button_CREATE,false);
		global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;global::_app->setting_scenery_replace_ground=replace;
		obj_timeline* root=nullptr;
		for(IntType id:Object::GetAll(ID_obj_timeline))if(!before.contains(id))
			if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY)root=row;
		check(root,"native source cache scenery root missing");const VarType rootSave=root->save_id;
		auto lookup=[&]{auto* row=ObjTypeOpt(obj_timeline,save_id_find(rootSave).ToInt());check(row,"native source cache root identity missing");return row;};
		auto resource=[&]{auto* row=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());check(row&&row->ready,"native source cache resource identity missing");return row;};
				auto update=[&]{tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;tl_update_matrix(scope);app_update_animate(scope,false,null_,true);};
				auto meshSnapshot=[&](const obj_resource* target=nullptr){
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				auto vertexKey=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native source cache vertex layout");
					QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v}){quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);return key;
				};
				const auto* res=target?target:resource();qint64 vertices=0,indices=0;
				out<<qint64(res->block_meshes.Size());
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const auto* mesh=ObjTypeOpt(obj_block_mesh,res->block_meshes.Value(m).ToInt());
					out<<quint8(mesh!=nullptr);if(!mesh)continue;
					out<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						const auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&vb->numIndices%3==0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native source cache actual vertex buffer missing");
						out<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices);
						QVector<QByteArray> ordered,triangles,vertexKeys;
						ordered.reserve(vb->numVertices);triangles.reserve(vb->numIndices/3);
						for(IntType j=0;j<vb->numVertices;++j)ordered.append(vertexKey(vb->vertexData.Value(j)));
						vertexKeys=ordered;
						for(IntType j=0;j<vb->numIndices;j+=3)
						{
							QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
							const auto block=vb->GetTriangleBlockPos(j/3);
							stream<<quint8(block.IsValid());
							if(block.IsValid())stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
							for(IntType c=0;c<3;++c)
							{
								const IntType v=vb->indexData.Value(j+c);check(v>=0&&v<vb->numVertices,"native source cache mesh index invalid");
								stream.writeRawData(ordered[v].constData(),32);
							}
							triangles.append(key);
						}
						std::sort(vertexKeys.begin(),vertexKeys.end());std::sort(triangles.begin(),triangles.end());
						for(const auto& key:vertexKeys)out<<key;
						for(const auto& key:triangles)out<<key;
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0,"native source cache floor geometry missing");
				return result;
			};
			auto draw=[&](const QString& label){
					const VarType oldFrom=global::_app->cam_work_from,oldXY=global::_app->cam_work_angle_look_xy,oldZ=global::_app->cam_work_angle_look_z,
						oldRoll=global::_app->cam_work_roll,oldFov=global::_app->setting_work_camera_fov;
					VecType center=point3D_mul_matrix(point3D(32,32,24),lookup()->matrix),dir(0,1,0),from=center-dir*112;
					int angle=-1;for(int test:{0,90,180,270})if(std::abs(lengthdir_x(1.0,test+180)-dir.Real(X_))<.001&&std::abs(lengthdir_y(1.0,test+180)-dir.Real(Y_))<.001)angle=test;
					check(angle>=0,"native source cache camera direction missing");
					global::_app->cam_work_from=point3D(from.Real(X_),from.Real(Y_),from.Real(Z_));global::_app->cam_work_angle_look_xy=angle;
					global::_app->cam_work_angle_look_z=0;global::_app->cam_work_roll=0;global::_app->setting_work_camera_fov=45;
					const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;const IntType oldView=global::render_view_current;
					global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
					global::render_lights=true;global::render_particles=false;global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
					app_update_cameras(e_renderer_STANDARD,false);const IntType surf=surface_require(null_,320,180);render_start(scope,surf,null_,StringType("image"),320,180);
					const VecType actualFrom=point3D(global::cam_from.Value(X_),global::cam_from.Value(Y_),global::cam_from.Value(Z_));
					const VecType actualTo=point3D(global::cam_to.Value(X_),global::cam_to.Value(Y_),global::cam_to.Value(Z_));
					check((actualFrom-from).GetLength()<.001&&(actualTo-actualFrom-dir).GetLength()<.001,"native source cache actual camera transform differs");
					render_high(scope);const IntType rendered=render_done();const QString png=QDir(folder).filePath(label+".png");
					check(surface_save(rendered,StringType(png)),"native source cache render save failed");surface_free(rendered);
					QImage image(png);check(image.size()==QSize(320,180),"native source cache render dimensions differ");
					global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
					global::_app->cam_work_from=oldFrom;global::_app->cam_work_angle_look_xy=oldXY;global::_app->cam_work_angle_look_z=oldZ;global::_app->cam_work_roll=oldRoll;global::_app->setting_work_camera_fov=oldFov;
					return image.convertToFormat(QImage::Format_RGBA8888);
				};


		update();draw("a-warm");const auto geometryA=meshSnapshot();const auto imageA=draw("a-reference");
		check(draw("a-repeat")==imageA,"native source cache repeated render differs");
		history_clear(scope);check(project_save(scope),"native source cache initial project save failed");const auto projectBytes=read(project);
		QElapsedTimer timer;timer.start();while(!QFileInfo(cache).isFile()&&timer.elapsed()<10000)QThread::msleep(5);
		QByteArray cacheRaw;check(Zstd::Decompress(cache,cacheRaw)&&!cacheRaw.isEmpty()&&uint8_t(cacheRaw[0])==5,"native source cache real keyed cache missing");
		const auto originalCache=read(cache);
		check(project_load(scope,StringType(project),true),"native source cache unchanged reopen failed");update();draw("a-reopen-warm");
		check(meshSnapshot()==geometryA&&draw("a-reopen")==imageA&&read(source)==bytesA&&read(project)==projectBytes,"native source cache unchanged reopen differs");
		const QByteArray digestA=resource()->scenery_source_digest;
		check(digestA.size()==32&&digestA==Gzip::Digest(source),"native source cache A provenance missing");
		const auto repacked=directory.filePath("repacked.schem"),repackedCache=repacked+".meshcache";
		Gzip::WriteCompressed(rawVersions[0],repacked,9);write(repackedCache,originalCache);
		check(read(repacked)!=bytesA&&Gzip::Digest(repacked)==digestA,"native source cache equivalent compression control failed");
		QElapsedTimer hitTimer;hitTimer.start();
		check(res_load_block_cache(Scope<obj_resource>(resource()),StringType(repackedCache),true),"native source cache decoded-equivalent hit rejected");
		const qint64 hitNs=hitTimer.nsecsElapsed();update();
		check(meshSnapshot()==geometryA&&draw("a-repacked")==imageA&&resource()->scenery_source_digest==digestA,"native source cache decoded-equivalent hit changed geometry or pixels");
		const auto raceSource=directory.filePath("different-source.schem"),raceCache=raceSource+".meshcache";write(raceSource,bytesB);
		res_save_block_cache(Scope<obj_resource>(resource()),StringType(raceCache));
		QElapsedTimer raceWait;raceWait.start();while(!QFileInfo(raceCache).isFile()&&raceWait.elapsed()<10000)QThread::msleep(5);
		check(QFileInfo(raceCache).isFile()&&!res_load_block_cache(Scope<obj_resource>(resource()),StringType(raceCache),true)&&meshSnapshot()==geometryA,"native source cache write mislabeled prior geometry");
		std::fprintf(stderr,"CACHE_SOURCE_PROVENANCE decoded_equivalent_hit=1 save_race_rejected=1 geometry=1 pixels=1\n");std::fflush(stderr);
		const QDateTime modified=QFileInfo(source).lastModified();
		write(source,bytesB);
		{
			QFile file(source);check(file.open(QIODevice::ReadWrite)&&file.setFileTime(modified,QFileDevice::FileModificationTime),"native source cache restore timestamp failed");
		}
		check(read(source)==bytesB&&QFileInfo(source).size()==bytesA.size()&&QFileInfo(source).lastModified()==modified&&read(cache)==originalCache,"native source cache edit identity control failed");
		std::fprintf(stderr,"CACHE_SOURCE_EDIT same_size=1 same_mtime=1 bytes_changed=1 old_cache_retained=1\n");std::fflush(stderr);
		check(!res_load_block_cache(Scope<obj_resource>(resource()),StringType(cache),true)&&meshSnapshot()==geometryA,"native source cache accepted edited bytes");
		check(project_load(scope,StringType(project),true),"native source cache changed reopen failed");update();draw("b-reopen-warm");
		const auto reopenedGeometry=meshSnapshot();const auto reopenedImage=draw("b-reopen");
		const QByteArray digestB=resource()->scenery_source_digest;
		check(digestB.size()==32&&digestB!=digestA&&digestB==Gzip::Digest(source),"native source cache B provenance missing");
		auto* changedResource=resource();global::res_edit=changedResource->id;QElapsedTimer reloadTimer;reloadTimer.start();
		action_res_block_settings(scope,changedResource->scenery_tl_all_types,changedResource->scenery_tl_types,changedResource->scenery_integrity,changedResource->scenery_palette,changedResource->scenery_randomize,changedResource->scenery_filter_enabled,changedResource->scenery_filter_mode,array_copy_1d(changedResource->scenery_filter_array));
		check(resource()==changedResource&&!load_active(),"native source cache explicit native reload failed");
		const qint64 reloadNs=reloadTimer.nsecsElapsed();update();draw("b-reload-warm");
		std::fprintf(stderr,"CACHE_SOURCE_TIMING decoded_equivalent_hit_ns=%lld explicit_reload_ns=%lld source_bytes=%lld\n",(long long)hitNs,(long long)reloadNs,(long long)bytesA.size());std::fflush(stderr);
		const auto correctedGeometry=meshSnapshot();const auto correctedImage=draw("b-reload");
		check(correctedGeometry!=geometryA&&correctedImage!=imageA&&read(source)==bytesB&&read(project)==projectBytes,"native source cache changed source positive missing");
		for(auto it=sources.constBegin();it!=sources.constEnd();++it)check(read(it.key())==it.value(),"native source cache authored fixture changed");
		const bool exact=reopenedGeometry==correctedGeometry&&reopenedImage==correctedImage;
		std::fprintf(stderr,"CACHE_SOURCE_RESULT geometry_a=%d pixels_a=%d geometry_b=%d pixels_b=%d raw_project=1 source=1 exact=%d\n",int(reopenedGeometry==geometryA),int(reopenedImage==imageA),int(reopenedGeometry==correctedGeometry),int(reopenedImage==correctedImage),int(exact));std::fflush(stderr);
		check(exact,"native source-backed cache retained stale geometry");
		const auto directId=action_res_import_world(scope,StringType("source-cache-direct"),StringType(QDir(directory.filePath("world-a")).filePath("region")),
			point3D(2,64,3),point3D(6,67,7),false,e_block_filter_REMOVE,ArrType(),StringType(".schem"));
		auto* direct=ObjTypeOpt(obj_resource,directId);check(direct&&direct->type==e_res_type_FROM_WORLD,"native cache direct world resource missing");
		QElapsedTimer deferred;deferred.start();int steps=0;
		auto* popup=ObjTypeOpt(obj_popup,global::_app->popup_loading);check(popup,"native cache direct popup missing");
		while(popup->load_script!=null_)
		{
			check(deferred.elapsed()<30000&&steps<256&&popup->load_object==directId&&!popup->load_wait,"native cache direct deferred owner/prompt/timeout");
			auto* owner=ObjTypeOpt(obj_resource,directId);check(owner,"native cache direct owner missing");
			global::load_folder=owner->load_directory;
			script_execute(ScopeAny(owner->id),{popup->load_script});++steps;
		}
		check(!load_active()&&steps>0&&direct->ready&&direct->block_meshes.Size()>0,"native cache direct deferred build failed");
		const auto snapshot=QDir(folder).filePath(direct->filename.ToStr().QStr()),snapshotCache=snapshot+".meshcache";
		QElapsedTimer writes;writes.start();
		while((!QFileInfo(snapshot).isFile()||!QFileInfo(snapshotCache).isFile())&&writes.elapsed()<10000)QThread::msleep(5);
		const QByteArray asyncDigest=Gzip::Digest(snapshot);const auto snapshotBytes=read(snapshot);
		check(asyncDigest.size()==32&&direct->scenery_source_digest==asyncDigest&&QFileInfo(snapshotCache).isFile(),"native cache async snapshot provenance missing");
		const auto directGeometry=meshSnapshot(direct);
		check(res_load_block_cache(Scope<obj_resource>(direct),StringType(snapshotCache),true)&&meshSnapshot(direct)==directGeometry&&direct->scenery_source_digest==asyncDigest&&read(snapshot)==snapshotBytes&&read(source)==bytesB&&read(project)==projectBytes,"native cache async source-backed hit changed geometry/source");
		std::fprintf(stderr,"CACHE_SOURCE_ASYNC_WORLD digest=1 keyed_hit=1 geometry=1 source=1\n");std::fflush(stderr);
		std::fprintf(stderr,"native source-backed cache freshness exact passed\n");std::fflush(stderr);
	}

	static bool RunNativeCacheSourceTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_CACHE_SOURCE_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native cache source startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||Region::loader->IsActive()||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativeCacheSource(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native cache source failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native cache source failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}


	static void CheckNativeSchematicPaletteIndex(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error){if(!ok)throw error;};
		struct Entry { QString name; BuilderState state; bool timeline=false; int legacyId=0,legacyData=0; };
		auto key=[](const BuilderState& state){
			return (quint64(state.blockId)<<17)|(quint64(state.stateId)<<1)|quint64(state.waterlogged);
		};
		auto parse=[&](const QString& name){
			const ArrType parsed=builder_read_block_state(StringType(name));
			Entry entry;entry.name=name;
			entry.state.stateId=uint16_t(parsed.Value(1).ToInt());
			entry.state.waterlogged=parsed.Value(2)>0;
			if(const auto* block=ObjTypeOpt(obj_block,parsed.Value(0).ToInt()))
			{
				entry.state.blockId=uint16_t(block->block_id);
				entry.timeline=block->timeline>0;
			}
			return entry;
		};
		QVector<Entry> modest;
		QSet<quint64> used;
		auto append=[&](QVector<Entry>& list,const Entry& entry){
			if(!entry.timeline&&!used.contains(key(entry.state)))
			{
				used.insert(key(entry.state));list.append(entry);
			}
		};
		for(const QString& name:{QString("minecraft:air"),QString("minecraft:stone"),QString("minecraft:dirt"),
			QString("minecraft:glass"),QString("minecraft:water[level=0]"),
			QString("minecraft:oak_slab[type=bottom,waterlogged=false]"),QString("minecraft:oak_slab[type=bottom,waterlogged=true]")})
			append(modest,parse(name));
		check(modest.size()>=6&&parse("minecraft:oak_slab[type=bottom,waterlogged=true]").state.waterlogged&&
			!parse("minecraft:oak_slab[type=bottom,waterlogged=false]").state.waterlogged,
			"native schematic ordinary wet/dry palette fixture unavailable");
		QVector<Entry> diverse=modest,others;
		QStringList names;
		for(IntType i=0;i<global::block_objs.Size();++i)
		{
			const auto* block=ObjTypeOpt(obj_block,global::block_objs.Value(i).ToInt());
			if(!block||block->timeline>0)continue;
			for(IntType j=0;j<block->mc_ids.Size();++j)
			{
				const auto& name=block->mc_ids.ValueRef(j);
				if(!name.IsString())continue;
				QString id=name.ToStr().QStr();
				if(!id.contains(':'))id="minecraft:"+id;
				if(id.startsWith("minecraft:")&&!id.contains('['))names.append(id);
			}
		}
		names.removeDuplicates();std::sort(names.begin(),names.end());
		auto solid=[&](const obj_block* block,const Entry& entry){
			if(!block||block->set_script>=0||block->generate_script>=0)return false;
			const VarType value=block_get_state_model(block->id,entry.state.stateId);
			if(!value.IsAnyReal())return false;
			const auto* variant=ObjTypeOpt(obj_block_load_variant,value.ToInt());
			if(!variant||!variant->model.IsArray()||variant->model_amount<=0)return false;
			for(IntType i=0;i<variant->model_amount;++i)
			{
				const auto* model=ObjTypeOpt(obj_block_render_model,variant->model.Value(i).ToInt());
				if(!model)return false;
				for(IntType f=0;f<block_faces;++f)
					if(!model->face_full.BoolValue(f)||model->face_min_depth.IntValue(f)!=e_block_depth_DEPTH0)return false;
			}
			return true;
		};
		for(const auto& name:names)
		{
			const ArrType parsed=builder_read_block_state(StringType(name));
			const auto* block=ObjTypeOpt(obj_block,parsed.Value(0).ToInt());
			if(!block||block->timeline>0||!block->has_visible_model)continue;
			const auto entry=parse(name);
			if(used.contains(key(entry.state)))continue;
			if(solid(block,entry))append(diverse,entry);
			else others.append(entry);
			if(diverse.size()==384)break;
		}
		for(const auto& entry:others)
		{
			if(diverse.size()>=384)break;
			append(diverse,entry);
		}
		check(diverse.size()>256,"native high-diversity schematic palette has insufficient genuine Minecraft states");
		QVector<BuilderState> duplicateStates;
		for(const auto& entry:diverse)duplicateStates.append(entry.state);
		{
			Section legacy({0,0,0},{16,16,16}),candidate({0,0,0},{16,16,16});
			for(int i=0;i<64;++i)
			{
				legacy.builder.palette.Append(duplicateStates[i]);
				candidate.builder.palette.Append(duplicateStates[i]);
			}
			legacy.builder.palette.Append(duplicateStates[0]);
			candidate.builder.palette.Append(duplicateStates[0]);
			SchematicSectionPaletteIndex lookup;
			for(int i=0;i<128;++i)
			{
				check(legacy.AddBuilderState(duplicateStates[0])==64&&lookup.Add(&candidate,duplicateStates[0])==64,
					"native schematic palette last-match duplicate control failed");
			}
			for(int i=64;i<70;++i)
			{
				check(legacy.AddBuilderState(duplicateStates[i])==lookup.Add(&candidate,duplicateStates[i])&&
					legacy.AddBuilderState(duplicateStates[i])==lookup.Add(&candidate,duplicateStates[i]),
					"native schematic index append and repeat changed");
			}
			check(legacy.builder.palette.Size()==candidate.builder.palette.Size(),"native schematic duplicate palette size changed");
			for(IntType i=0;i<legacy.builder.palette.Size();++i)
				{
					const auto a=legacy.builder.palette.Value(i),b=candidate.builder.palette.Value(i);
					check(a.blockId==b.blockId&&a.stateId==b.stateId&&a.waterlogged==b.waterlogged,
						"native schematic duplicate palette order changed");
				}
		}
		std::fprintf(stderr,"SCHEM_PALETTE_FIXTURE modest=%d diverse=%d genuine_ids=%d\n",modest.size(),diverse.size(),names.size());
		std::fflush(stderr);
		QVector<Entry> legacy;
		for(int id:{0,1,3,4,5,12,13,20})
		{
			Entry e;e.legacyId=id;e.legacyData=0;
			if(id>0&&global::legacy_block_set[id])
			{
				e.state.stateId=uint16_t(global::legacy_block_state_id[id][0].ToInt());
				if(const auto* b=ObjTypeOpt(obj_block,global::legacy_block_obj[id][0]))
				{
					e.state.blockId=uint16_t(b->block_id);e.timeline=b->timeline>0;
				}
			}
			check(!e.timeline,"native legacy schematic unexpectedly has timeline block");
			legacy.append(e);
		}
		struct Fixture { QString name; int width,length,height; QVector<Entry> entries; bool legacy; };
		const QVector<Fixture> fixtures{
			{"modest",32,16,16,modest,false},
			{"diverse",32,32,32,diverse,false},
			{"legacy",32,16,16,legacy,true}
		};
		for(const auto& f:fixtures)
		{
			const int cells=f.width*f.length*f.height;
			auto slot=[&](int x,int y,int z){
				const int local=(x&15)+16*(z&15)+256*(y&15);
				const int section=x/16+17*(z/16)+37*(y/16);
				return (local+section*17)%f.entries.size();
			};
			QByteArray nbt,blockData,legacyData;
			for(int y=0;y<f.height;++y)
				for(int z=0;z<f.length;++z)
					for(int x=0;x<f.width;++x)
					{
						const int p=slot(x,y,z);
						if(f.legacy)
						{
							blockData.append(char(f.entries[p].legacyId));legacyData.append(char(f.entries[p].legacyData));
						}
						else
						{
							unsigned v=unsigned(p);
							while(v>=128){blockData.append(char((v&127)|128));v>>=7;}
							blockData.append(char(v));
						}
					}
			QDataStream bytes(&nbt,QIODevice::WriteOnly);bytes.setByteOrder(QDataStream::BigEndian);
			auto name=[&](const QByteArray& value){bytes<<quint16(value.size());if(!value.isEmpty())bytes.writeRawData(value.constData(),value.size());};
			auto tag=[&](quint8 type,const QByteArray& value){bytes<<type;name(value);};
			auto array=[&](const QByteArray& label,const QByteArray& value){
				tag(7,label);bytes<<qint32(value.size());
				check(bytes.writeRawData(value.constData(),value.size())==value.size(),"native schematic NBT array write failed");
			};
			tag(10,"Schematic");
			tag(2,"Width");bytes<<qint16(f.width);tag(2,"Length");bytes<<qint16(f.length);tag(2,"Height");bytes<<qint16(f.height);
			if(f.legacy)
			{
				tag(8,"Materials");name("Alpha");
				array("Blocks",blockData);array("Data",legacyData);
				tag(9,"TileEntities");bytes<<quint8(10)<<qint32(0);
			}
			else
			{
				tag(3,"Version");bytes<<qint32(2);tag(3,"DataVersion");bytes<<qint32(3700);
				tag(3,"PaletteMax");bytes<<qint32(f.entries.size());
				tag(10,"Palette");
				for(int i=0;i<f.entries.size();++i){tag(3,f.entries[i].name.toUtf8());bytes<<qint32(i);}
				bytes<<quint8(0);
				array("BlockData",blockData);
				tag(11,"Offset");bytes<<qint32(3)<<qint32(0)<<qint32(0)<<qint32(0);
				tag(10,"Metadata");bytes<<quint8(0);
				tag(9,"BlockEntities");bytes<<quint8(10)<<qint32(0);
			}
			tag(9,"Entities");bytes<<quint8(10)<<qint32(0);bytes<<quint8(0);
			check(bytes.status()==QDataStream::Ok&&cells>0,"native valid schematic NBT generation failed");
			QByteArray expected,actual;
			QDataStream oracle(&expected,QIODevice::WriteOnly),output(&actual,QIODevice::WriteOnly);
			const int nx=(f.width+15)/16,ny=(f.length+15)/16,nz=(f.height+15)/16;
			oracle<<qint64(0)<<qint64(nx*ny*nz);
			output<<qint64(0)<<qint64(nx*ny*nz);
			for(int sz=0;sz<nz;++sz)
				for(int sy=0;sy<ny;++sy)
					for(int sx=0;sx<nx;++sx)
					{
						const int px=sx*16,py=sy*16,pz=sz*16;
						const int wx=std::min(16,f.width-px),wy=std::min(16,f.length-py),wz=std::min(16,f.height-pz);
						Section section({px,pz,py},{wx,wz,wy});
						SchematicSectionPaletteIndex lookup;
						QVector<BuilderState> palette;
						QVector<quint16> indices;
						for(int z=0;z<wz;++z)
							for(int y=0;y<wy;++y)
								for(int x=0;x<wx;++x)
								{
									const auto state=f.entries[slot(px+x,pz+z,py+y)].state;
									int p=palette.size()-1;
									for(;p>=0;--p)
										if(palette[p].blockId==state.blockId&&palette[p].stateId==state.stateId&&palette[p].waterlogged==state.waterlogged)break;
									if(p<0){p=palette.size();palette.append(state);}
									indices.append(quint16(p));
									const IntType actualIndex=(!f.legacy&&f.entries.size()>=64)?lookup.Add(&section,state):section.AddBuilderState(state);
									section.builder.paletteIndices[indices.size()-1]=actualIndex;
								}
						oracle<<qint64(px)<<qint64(py)<<qint64(pz)<<qint64(wx)<<qint64(wy)<<qint64(wz)<<qint64(palette.size());
						for(const auto& state:palette)oracle<<quint16(state.blockId)<<quint16(state.stateId)<<quint8(state.waterlogged);
						oracle<<qint64(indices.size());
						for(quint16 p:indices)oracle<<p;
						const auto& b=section.builder;
						output<<qint64(b.pos.x)<<qint64(b.pos.y)<<qint64(b.pos.z)<<qint64(b.size.x)<<qint64(b.size.y)<<qint64(b.size.z)<<qint64(b.palette.Size());
						for(IntType p=0;p<b.palette.Size();++p)
						{
							const auto& state=b.palette.Value(p);
							output<<quint16(state.blockId)<<quint16(state.stateId)<<quint8(state.waterlogged);
						}
						output<<qint64(b.sizeTotal);
						for(IntType p=0;p<b.sizeTotal;++p)output<<quint16(b.paletteIndices.Value(p));
					}
			check(oracle.status()==QDataStream::Ok&&output.status()==QDataStream::Ok&&actual==expected,
				"native schematic palette order/indices differ from independent reverse-search oracle");
			struct MeshData
			{
				QByteArray wire,ordered,triangles,vertices,inventory;
			};
			auto meshDigest=[&](obj_resource* res,MeshData* details=nullptr){
				check(res&&res->ready&&res->block_meshes.Size()>0,"native schematic mesh inventory missing");
				QByteArray data;QDataStream out(&data,QIODevice::WriteOnly);
				MeshData contents;
				QDataStream ordered(&contents.ordered,QIODevice::WriteOnly),triangles(&contents.triangles,QIODevice::WriteOnly),
					allVertices(&contents.vertices,QIODevice::WriteOnly),inventory(&contents.inventory,QIODevice::WriteOnly);
				auto describeVertex=[](const Vertex& v){
					static_assert(sizeof(Vertex)==32,"unexpected native mesh vertex layout");
					QByteArray result;QDataStream stream(&result,QIODevice::WriteOnly);
					for(float value:{v.x,v.y,v.z,v.u,v.v})
					{
						quint32 bits;std::memcpy(&bits,&value,sizeof(bits));stream<<bits;
					}
					stream<<quint32(v.data1)<<quint32(v.data2)<<quint32(v.tangent);
					return result;
				};
				inventory<<qint64(res->block_meshes.Size());
				out<<qint64(res->block_meshes.Size());
				qint64 vertices=0,indices=0,meshes=0;
				for(IntType m=0;m<res->block_meshes.Size();++m)
				{
					const IntType id=res->block_meshes.Value(m).ToInt();
					const auto* mesh=ObjTypeOpt(obj_block_mesh,id);
					out<<quint8(mesh!=nullptr);inventory<<quint8(mesh!=nullptr);
					if(!mesh)continue;
					++meshes;
					out<<qint64(mesh->block_vbuffer_render_order.Size());inventory<<qint64(mesh->block_vbuffer_render_order.Size());
					for(IntType i=0;i<mesh->block_vbuffer_render_order.Size();++i)
					{
						const IntType index=mesh->block_vbuffer_render_order.Value(i).ToInt();
						auto* vb=FindVertexBuffer(mesh->block_vbuffer.Value(index).ToInt());
						check(vb&&vb->valid&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&
							vb->vertexData.Size()>=vb->numVertices&&vb->indexData.Size()>=vb->numIndices,
							"native schematic actual mesh vertex bytes missing");
						out<<qint64(index);vb->Write(out);
						if(details)
						{
							inventory<<qint64(index)<<qint64(vb->numVertices)<<qint64(vb->numIndices)
								<<qint64(vb->GetWriteBytes());
							ordered<<qint64(index)<<qint64(vb->numIndices);
							triangles<<qint64(index)<<qint64(vb->numIndices);
							allVertices<<qint64(index)<<qint64(vb->numVertices);
							QVector<QByteArray> keys,vertexKeys;
							check(vb->numIndices%3==0,
								"native schematic triangle diagnostic invalid count");
							keys.reserve(int(vb->numIndices/3));vertexKeys.reserve(int(vb->numVertices));
							for(IntType v=0;v<vb->numVertices;++v)
								vertexKeys.append(describeVertex(vb->vertexData.Value(v)));
							for(IntType p=0;p<vb->numIndices;p+=3)
							{
								QByteArray key;QDataStream stream(&key,QIODevice::WriteOnly);
								const auto block=vb->GetTriangleBlockPos(p/3);
								stream<<quint8(block.IsValid());
								if(block.IsValid())
									stream<<qint32(block.x)<<qint32(block.y)<<qint32(block.z)<<quint8(block.doubleBlock);
								for(IntType corner=0;corner<3;++corner)
								{
									const IntType vertex=vb->indexData.Value(p+corner);
									check(vertex>=0&&vertex<vb->numVertices,"native schematic triangle index outside buffer");
									stream.writeRawData(vertexKeys[int(vertex)].constData(),32);
								}
								ordered<<key;
								keys.append(key);
							}
							std::sort(keys.begin(),keys.end());
							std::sort(vertexKeys.begin(),vertexKeys.end());
							for(const auto& key:keys)triangles<<key;
							for(const auto& key:vertexKeys)allVertices<<key;
						}
						vertices+=vb->numVertices;indices+=vb->numIndices;
					}
				}
				check(vertices>0&&indices>0&&meshes>0&&out.status()==QDataStream::Ok,"native schematic geometry empty");
				QByteArray digest=QCryptographicHash::hash(data,QCryptographicHash::Sha256);
				if(details){contents.wire=data;*details=std::move(contents);}
				std::fprintf(stderr,"SCHEM_PALETTE_MESH %s meshes=%lld vertices=%lld indices=%lld sha=%s\n",
					qPrintable(f.name),(long long)meshes,(long long)vertices,(long long)indices,digest.toHex().constData());
				std::fflush(stderr);
				return digest;
			};
			QByteArray baselineMesh;
			MeshData baselineDetails;
			QImage baselineRender;
			const bool renderFixture=f.name=="diverse";
			const bool deterministicControl=f.name=="modest"||renderFixture;
			const int originalWorkers=omp_get_max_threads();
			for(int rep=0;rep<(deterministicControl?4:2);++rep)
			{
				const bool deterministic=rep>=2;
				if(rep==2)
				{
					omp_set_num_threads(1);
					baselineMesh.clear();baselineDetails=MeshData{};baselineRender=QImage();
				}
				check(omp_get_max_threads()==(deterministic?1:originalWorkers),"native schematic worker count changed");
				project_reset(scope);
				QTemporaryDir directory;
				check(directory.isValid(),"native schematic palette owned directory missing");
				const QString source=directory.filePath(f.legacy?"fixture.schematic":"fixture.schem");
				const QString project=directory.filePath("palette.miproject");
				global::_app->project_folder=StringType(directory.path());
				global::_app->project_name=StringType("palette fixture");
				global::_app->project_file=StringType(project);
				check(Gzip::Compress(nbt,source)&&!QFileInfo::exists(source+".meshcache"),"native valid schematic creation failed");
				const IntType resId=new_res(scope,StringType(source),e_res_type_SCHEMATIC);
				auto* res=ObjTypeOpt(obj_resource,resId);
				check(res,"native schematic resource creation failed");
				const VarType resSave=res->save_id;
				res->loaded=true;
				res_load(ScopeAny(resId));project_reset_loaded(scope);
				check(res->ready&&res->block_meshes.Size()>0,"native schematic fresh import did not produce mesh");
				MeshData details;
				const auto mesh=meshDigest(res,&details);
				if(baselineMesh.isEmpty()){baselineMesh=mesh;baselineDetails=std::move(details);}
				else
				{
					const bool rawEqual=baselineDetails.wire==details.wire;
					const bool semanticEqual=baselineDetails.inventory==details.inventory&&
						baselineDetails.triangles==details.triangles&&baselineDetails.vertices==details.vertices;
					std::fprintf(stderr,"SCHEM_PALETTE_GEOMETRY %s workers=%lld raw_equal=%d semantic_equal=%d\n",
						qPrintable(f.name),(long long)thread_get_number(),int(rawEqual),int(semanticEqual));
					check(semanticEqual,"native schematic oriented triangle or vertex multiset changed");
					check((!deterministic&&originalWorkers>1)||rawEqual,"native schematic deterministic raw geometry changed");
				}
				if(renderFixture)
				{
					auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
					check(bench,"native schematic bench missing");
					const VarType tab=global::_app->bench_tab,place=global::_app->setting_place_new,old=bench->scenery,
						replace=global::_app->setting_scenery_replace_ground;
					const auto before=Object::GetAll(ID_obj_timeline);
					bench->scenery=resId;global::_app->bench_tab=e_bench_tab_SCHEMATIC;
					global::_app->setting_place_new=false;global::_app->setting_scenery_replace_ground=false;
					action_bench_create(scope,e_bench_button_CREATE,false);
					global::_app->bench_tab=tab;global::_app->setting_place_new=place;bench->scenery=old;
					global::_app->setting_scenery_replace_ground=replace;
					obj_timeline* row=nullptr;
					for(IntType id:Object::GetAll(ID_obj_timeline))
						if(!before.contains(id))
							if(auto* tl=ObjTypeOpt(obj_timeline,id);tl&&tl->type==e_tl_type_SCENERY)row=tl;
					check(row,"native schematic scene timeline missing");
					const VarType rowSave=row->save_id;
					auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
					check(camera,"native schematic framing camera missing");
					const VarType cameraSave=camera->save_id;
					auto field=[](obj_timeline* tl,IntType vid,RealType v){tl->value[vid]=v;tl->value_default[vid]=v;};
					field(camera,e_value_POS_X,f.width*8);field(camera,e_value_POS_Y,-f.width*32);
					field(camera,e_value_POS_Z,f.height*8);
					field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);
					field(camera,e_value_CAM_FOV,45);global::_app->project_render_distance=4096;
					tl_deselect_all();tl_update_list(scope);project_update_counts();
					for(IntType id:Object::GetAll(ID_obj_timeline))
						if(auto* tl=ObjTypeOpt(obj_timeline,id))tl->update_matrix=true;
					tl_update_matrix(scope);
					auto draw=[&](const QString& label){
						const VarType pass=global::_app->project_render_pass,active=global::render_active;
						const IntType view=global::render_view_current;
						global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");
						global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
						global::render_lights=true;global::render_particles=false;global::render_effects=false;
						global::render_background=true;global::render_watermark=false;global::render_hidden=false;
						app_update_cameras(e_renderer_STANDARD,false);
						const IntType surf=surface_require(null_,320,180);
						render_start(scope,surf,save_id_find(cameraSave).ToInt(),StringType("image"),320,180);
						render_high(scope);const IntType rendered=render_done();
						const QString path=directory.filePath(label+".png");
						check(surface_save(rendered,StringType(path)),"native schematic render save failed");
						surface_free(rendered);QImage image(path);
						check(image.size()==QSize(320,180),"native schematic render dimensions changed");
						global::_app->project_render_pass=pass;global::render_active=active;global::render_view_current=view;
						return image.convertToFormat(QImage::Format_RGBA8888);
					};
					draw("warm");const auto image=draw("visible");
					check(draw("visible-repeat")==image,"native schematic reference image unstable");
					if(baselineRender.isNull())baselineRender=image;
					else check(baselineRender==image,"native schematic repeated fresh import rendered pixels changed");
					action_tl_hide(scope,row->id);
					const auto hidden=draw("hidden");
					check(draw("hidden-repeat")==hidden&&hidden!=image,"native schematic visible positive control failed");
					action_tl_hide(scope,row->id);
					check(draw("restored")==image,"native schematic visibility restore changed image");
					if(rep==1||rep==3)
					{
						check(project_save(scope),"native schematic project save failed");
						auto read=[&](const QString& path){QFile file(path);check(file.open(QIODevice::ReadOnly),"native schematic file read failed");return file.readAll();};
						const auto projectBytes=read(project),sourceBytes=read(source);
						check(project_load(scope,StringType(project),true),"native schematic project reopen failed");
						auto* reopened=ObjTypeOpt(obj_resource,save_id_find(resSave).ToInt());
						check(reopened&&ObjTypeOpt(obj_timeline,save_id_find(rowSave).ToInt())&&meshDigest(reopened)==mesh,
							"native schematic saved resource/geometry changed");
						draw("reopen-warm");
						check(draw("reopen")==image&&draw("reopen-repeat")==image,"native schematic reopened image changed");
						check(project_save(scope)&&read(project)==projectBytes&&read(source)==sourceBytes,"native schematic reopen changed project/source bytes");
					}
				}
				project_reset(scope);
			}
			omp_set_num_threads(originalWorkers);
			check(omp_get_max_threads()==originalWorkers,"native schematic worker count restore failed");
			if(deterministicControl)
				std::fprintf(stderr,"SCHEM_PALETTE_DETERMINISTIC %s exact raw repeated import passed workers=1\n",qPrintable(f.name));
		}
		std::fprintf(stderr,"native schematic palette exact order indices mesh render and reopen passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeSchematicPaletteIndexTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SCHEMATIC_PALETTE_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native schematic palette startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeSchematicPaletteIndex(scope);project_reset(scope);qApp->exit(0);
		}catch(const QString& error){
			std::fprintf(stderr,"native schematic palette failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		}catch(const std::exception& error){
			std::fprintf(stderr,"native schematic palette failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeCustomDepthSort(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error){if(!ok)throw error;};
		for(int fixture:{8,128,256,512,-254,-255})
		{
			const bool shared=fixture<0;
			const int count=shared?-fixture:fixture;
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model depth-order directory missing");
			const QString project=directory.filePath("depth-order.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("depth-order");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(255,255,255,255));
			check(texture.save(directory.filePath("rig.png")), "native model depth-order texture save failed");
			QJsonArray parts;
			for(int p=0;p<count;++p)
			{
				RealType depth=0;
				if(!shared)
				{
					if(p==0)depth=1;else if(p==1)depth=2;
					else if(p%7!=0)depth=(p%2?1:-1)*(1+((count-p)/4)*.25);
				}
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"depth",depth},
					{"position",QJsonArray{p<2?0:(p%8)*12,p<2?0:(p/8)%8*12,p==1?12:0}}};
				if(p<3||p%64==0)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","depth-order rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model depth-order model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==count,"native imported model part count invalid");

			const VarType rootSave=root->save_id;
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
			check(camera,"native depth-order camera missing");
			const VarType cameraSave=camera->save_id;
			auto lookup=[&](const VarType& id){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(id).ToInt());
				check(row,"native render depth stable timeline missing");
				return row;
			};
			auto rows=[&]{
				QVector<obj_timeline*> result;
				auto* parent=lookup(rootSave);
				check(ds_list_size(parent->part_list)==count,"native render depth model part inventory changed");
				for(IntType p=0;p<count;++p)
				{
					auto* row=ObjTypeOpt(obj_timeline,DsList(parent->part_list).Value(p).ToInt());
					check(row&&row->type==e_tl_type_MODEL_PART&&row->part_of==parent->id&&
						row->model_part_name==StringType(QString("joint-%1").arg(p)),"native render depth part identity changed");
					result.append(row);
				}
				return result;
			};
			auto field=[](obj_timeline* row,IntType vid,const VarType& v){
				row->value[vid]=v;row->value_default[vid]=v;
			};
			auto update=[&]{
				tl_update_list(scope);project_update_counts();
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
				tl_update_matrix(scope);
			};
			auto partsRows=rows();
			if(shared)
			{
				root->render_depth_custom=true;root->render_depth=RealType(3.25);
			}
			for(int p=0;p<count;++p)
			{
				auto* row=partsRows[p];
				const auto* part=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
				check(part,"native render depth part model missing");
				check(row->render_depth==part->render_depth,"native authored model part depth not loaded");
				field(row,e_value_ALPHA,RealType(.5));
				if(p<2)field(row,e_value_RGB_MUL,IntType(p==0?c_red:c_green));
				row->alpha_mode=e_alpha_mode_BLEND;
				if(p<3||p%64==0)
				{
					tl_update_render_res(ScopeAny(row->id));
					check(row->render_res_diffuse==skinId&&row->model_part_shape_tex.Size()>0&&
						row->model_part_shape_tex.Value(0)==skin->model_texture,"native depth order actual texture missing");
				}
			}
			tl_update_depth(ScopeAny(root->id));
			field(camera,e_value_POS_X,RealType(4));field(camera,e_value_POS_Y,RealType(-90));field(camera,e_value_POS_Z,RealType(4));
			field(camera,e_value_ROT_X,RealType(0));field(camera,e_value_ROT_Y,RealType(0));field(camera,e_value_ROT_Z,RealType(0));
			field(camera,e_value_CAM_FOV,RealType(45));
			global::_app->project_render_alpha_mode=e_alpha_mode_BLEND;
			global::_app->project_render_distance=4096;
			tl_deselect_all();update();
			IntType customNegative=0,customPositive=0,automaticCount=0;
			for(auto* row:partsRows)
			{
				if(row->render_depth_custom_current>0&&row->render_depth_current<IntType(0))++customNegative;
				else if(row->render_depth_custom_current>0&&row->render_depth_current>IntType(0))++customPositive;
				else if(!(row->render_depth_custom_current>0))++automaticCount;
				check(row->value_inherit.Value(e_value_ALPHA)==RealType(.5),"native depth blend inherited alpha not applied");
				if(shared)check(row->render_depth_custom_current>0&&row->render_depth_current==RealType(3.25),
					"native inherited equal depth fixture not applied");
			}
			check(shared?(customPositive==count):(customNegative>0&&customPositive>0&&automaticCount>0),
				"native depth fixture did not contain real negative/positive/automatic mix");
			std::fprintf(stderr,"CUSTOM_DEPTH_FIXTURE count=%d shared=%d negative=%lld positive=%lld automatic=%lld\n",
				count,int(shared),(long long)customNegative,(long long)customPositive,(long long)automaticCount);
			auto nativeList=[](IntType list){
				QVector<IntType> result;
				for(IntType p=0;p<ds_list_size(list);++p)result.append(DsList(list).Value(p).ToInt());
				return result;
			};
			auto oracle=[&](const VarType& ownerLists){
				QVector<IntType> expectedDefault,expectedCustom,negative,positive,automatic;
				for(int pass=0;pass<2;++pass)
					for(IntType id:nativeList(global::_app->project_timeline_list))
					{
						const auto* row=ObjTypeOpt(obj_timeline,id);
						check(row,"native render list invalid timeline");
						const bool scenery=row->type==e_tl_type_SCENERY||row->type==e_tl_type_STRUCTURE;
						if(scenery!=(pass==1))continue;
						if((row->render_depth_custom_current>0&&row->render_depth_current==IntType(0))||
							(!(row->render_depth_custom_current>0)&&row->value_inherit.Value(e_value_ALPHA)>=IntType(1)))
							expectedDefault.append(id);
						else expectedCustom.append(id);
					}
				check(nativeList(global::render_list_default)==expectedDefault&&nativeList(global::render_list_custom)==expectedCustom,
					"native render depth default/custom classification changed");
				QHash<IntType,RealType> distances;
				for(IntType id:expectedCustom)
				{
					const auto* row=ObjTypeOpt(obj_timeline,id);
					if(row->render_depth_custom_current>0)
					{
						auto& list=row->render_depth_current<IntType(0)?negative:positive;
						int lo=0,hi=list.size();
						while(lo<hi)
						{
							const auto* prev=ObjTypeOpt(obj_timeline,list[(lo+hi)/2]);
							if(prev->render_depth_current<=row->render_depth_current)lo=(lo+hi)/2+1;
							else hi=(lo+hi)/2;
						}
						list.insert(lo,id);
					}
					else
					{
						const RealType distance=sqr(row->world_pos.Value(X_)-global::cam_from.RealValue(X_))+
							sqr(row->world_pos.Value(Y_)-global::cam_from.RealValue(Y_))+
							sqr(row->world_pos.Value(Z_)-global::cam_from.RealValue(Z_));
						const RealType stored=row->render_sort_distance;
						check(distance==stored||(std::isnan(distance)&&std::isnan(stored)),"native automatic distance value changed");
						distances.insert(id,distance);
						int lo=0,hi=automatic.size();
						while(lo<hi)
						{
							const int mid=(lo+hi)/2;
							if(distances.value(automatic[mid])>=distance)lo=mid+1;else hi=mid;
						}
						automatic.insert(lo,id);
					}
				}
				positive+=automatic;
				check(nativeList(ownerLists.Value(e_depth_list_NEGATIVE).ToInt())==negative&&
					nativeList(ownerLists.Value(e_depth_list_POSITIVE).ToInt())==positive,
					"native render depth order differs from original stable upper-bound oracle");
				QByteArray result;QDataStream out(&result,QIODevice::WriteOnly);
				for(const auto* list:{&expectedDefault,&negative,&positive})
				{
					out<<qint64(list->size());
					for(IntType id:*list)out<<ObjTypeOpt(obj_timeline,id)->save_id.ToStr().QStr();
				}
				return result;
			};
			auto moveCamera=[&](int view){
				auto* row=lookup(cameraSave);
				field(row,e_value_POS_X,RealType(4+view*2));field(row,e_value_POS_Y,RealType(-90-view*3));
				row->update_matrix=true;tl_update_matrix(scope);
			};
			struct Capture{QImage image;QByteArray order;};
			auto draw=[&](int view,IntType renderer,IntType pass,const QString& label){
				moveCamera(view);
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=pass;
				global::render_active=StringType("image");global::render_view_current=null_;
				global::renderer_current=renderer;global::render_lights=true;global::render_particles=false;
				global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
				app_update_cameras(renderer,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,lookup(cameraSave)->id,StringType("image"),320,180);
				render_high(scope);const IntType done=render_done();
				const QString path=directory.filePath(label+".png");
				check(surface_save(done,StringType(path)),"native custom depth image save failed");
				surface_free(done);
				QImage image(path);
				check(image.size()==QSize(320,180),"native custom depth image size changed");
				check(global::cam_from.RealValue(X_)==4+view*2&&global::cam_from.RealValue(Y_)==-90-view*3,
					"native camera movement did not reach renderer");
				const auto order=oracle(global::_app->render_depth_list);
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return Capture{image.convertToFormat(QImage::Format_RGBA8888),order};
			};
			const auto hp=global::_app->history_pos,ha=global::_app->history_amount;
			QVector<Capture> reference;
			for(int v=0;v<4;++v)draw(v,e_renderer_STANDARD,e_render_pass_COMBINED,QString("warm-%1").arg(v));
			for(int v=0;v<4;++v)reference.append(draw(v,e_renderer_STANDARD,e_render_pass_COMBINED,QString("ref-%1").arg(v)));
			check(draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"reference-repeat").image==reference[0].image,
				"native original custom render reference unstable");
			if((count==128||count==512)&&!shared)
			{
				auto diff=[](const QImage& a,const QImage& b){
					int pixels=0;
					for(int y=0;y<a.height();++y)
						for(int x=0;x<a.width();++x)pixels+=a.pixel(x,y)!=b.pixel(x,y);
					return pixels;
				};
				auto diagnostics=[&](const char* label){
					for(int p=0;p<2;++p)
					{
						const auto* row=partsRows[p];
						const auto* part=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
						check(part&&ds_list_size(part->shape_list)==1,"native overlap part shape missing");
						const IntType shape=DsList(part->shape_list).Value(0).ToInt();
						const auto* vb=FindVertexBuffer(DsMap(row->model_shape_vbuffer_map).Value(shape).ToInt());
						const auto matrix=row->model_part_shape_render_matrix.Value(0);
						const auto center=point3D_project(point3D(row->world_pos.Value(X_)+4,row->world_pos.Value(Y_)+4,
							row->world_pos.Value(Z_)+4),global::view_proj_matrix,IntType(320),IntType(180));
						const bool projection=!global::point3D_project_error&&center.RealValue(X_)>0&&center.RealValue(X_)<320&&
							center.RealValue(Y_)>0&&center.RealValue(Y_)<180;
						std::fprintf(stderr,"CUSTOM_DEPTH_PAIR %s p=%d id=%lld hidden=%d visibility=%d shape_hidden=%d depth=%.6f alpha=%.6f rgb=%08x vertices=%lld indices=%lld pos=(%.6f,%.6f,%.6f) shape_matrix=(%.6f,%.6f,%.6f) center=(%.6f,%.6f) projected=%d\n",
							label,p,(long long)row->id,int(row->hide>0),int(row->render_visible>0),
							int(row->model_part_shape_hidden.Value(0)>0),row->render_depth_current.ToReal(),
							row->value_inherit.Value(e_value_ALPHA).ToReal(),unsigned(row->value_inherit.Value(e_value_RGB_MUL).ToInt()),
							(long long)(vb?vb->numVertices:0),(long long)(vb?vb->numIndices:0),
							row->world_pos.Value(X_).ToReal(),row->world_pos.Value(Y_).ToReal(),row->world_pos.Value(Z_).ToReal(),
							matrix.Value(IntType(12)).ToReal(),matrix.Value(IntType(13)).ToReal(),matrix.Value(IntType(14)).ToReal(),
							center.RealValue(X_),center.RealValue(Y_),int(projection));
						std::fflush(stderr);
						check(vb&&vb->completed&&vb->numVertices>0&&vb->numIndices>0&&
							row->render_res_diffuse==skinId&&row->model_part_shape_tex.Value(0)==skin->model_texture&&
							sprite_exists(skin->model_texture)&&projection&&!(row->model_part_shape_hidden.Value(0)>0)&&
							row->value_inherit.Value(e_value_ALPHA)==RealType(.5)&&
							row->value_inherit.Value(e_value_RGB_MUL)==IntType(p==0?c_red:c_green),
							"native overlap pair has no actual authored visible geometry/color");
					}
				};
				QVector<VarType> hidden;
				for(auto* row:partsRows)hidden.append(row->hide);
				for(int p=2;p<count;++p)partsRows[p]->hide=true;
				render_world_changed();
				draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-isolated-warm");
				const auto isolated=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-isolated");
				diagnostics("both");
				check(partsRows[0]->render_visible>0&&partsRows[1]->render_visible>0&&
					partsRows[0]->world_pos.Value(X_)==partsRows[1]->world_pos.Value(X_)&&
					partsRows[0]->world_pos.Value(Z_)==partsRows[1]->world_pos.Value(Z_)&&
					partsRows[1]->world_pos.Value(Y_)-partsRows[0]->world_pos.Value(Y_)==IntType(12),
					"native overlap actual visible pair does not share X/Z with exact Y depth separation");
				partsRows[0]->hide=true;partsRows[1]->hide=false;render_world_changed();
				const auto second=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-second");
				partsRows[0]->hide=false;partsRows[1]->hide=true;render_world_changed();
				const auto first=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-first");
				partsRows[0]->hide=true;partsRows[1]->hide=true;render_world_changed();
				const auto empty=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-empty");
				const int firstPixels=diff(first.image,empty.image),secondPixels=diff(second.image,empty.image);
				int overlap=0;
				for(int y=0;y<empty.image.height();++y)
					for(int x=0;x<empty.image.width();++x)
						overlap+=first.image.pixel(x,y)!=empty.image.pixel(x,y)&&second.image.pixel(x,y)!=empty.image.pixel(x,y);
				std::fprintf(stderr,"CUSTOM_DEPTH_PAIR_VISIBLE first=%d second=%d overlap=%d isolated=%d different_layers=%d\n",
					firstPixels,secondPixels,overlap,diff(isolated.image,empty.image),diff(first.image,second.image));
				std::fflush(stderr);
				check(firstPixels>0&&secondPixels>0&&overlap>0&&diff(first.image,second.image)>0,
					"native overlap layers not separately visible and physically overlapping");
				partsRows[0]->hide=false;partsRows[1]->hide=false;render_world_changed();
				check(draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-isolated-restored").image==isolated.image,
					"native isolated overlap visibility restore changed pixels");
				const auto a=partsRows[0]->render_depth,b=partsRows[1]->render_depth;
				partsRows[0]->render_depth=b;partsRows[1]->render_depth=a;
				tl_update_depth(ScopeAny(root->id));update();render_world_changed();
				const auto swapped=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-swapped");
				diagnostics("swapped");
				const int pixels=diff(swapped.image,isolated.image);
				std::fprintf(stderr,"CUSTOM_DEPTH_OVERLAP differing_pixels=%d order_changed=%d\n",pixels,int(swapped.order!=isolated.order));
				std::fflush(stderr);
				check(pixels>0&&swapped.order!=isolated.order,"native transparent overlap depth positive control failed");
				partsRows[0]->render_depth=a;partsRows[1]->render_depth=b;
				tl_update_depth(ScopeAny(root->id));update();render_world_changed();
				check(draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-isolated-depth-restored").image==isolated.image,
					"native isolated custom depth restore changed pixels");
				for(int p=0;p<count;++p)partsRows[p]->hide=hidden[p];
				render_world_changed();
				const auto restored=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"overlap-restored");
				check(restored.image==reference[0].image&&restored.order==reference[0].order,
					"native full workload custom depth overlap restore changed pixels/order");
			}
			IntType genuineCustom=0;
			for(IntType id:nativeList(global::render_list_custom))
				if(ObjTypeOpt(obj_timeline,id)->render_depth_custom_current>0)++genuineCustom;
			check(genuineCustom==customNegative+customPositive+(shared?1:0),"native actual custom depth count changed");
			if(shared&&(count==254||count==255))
				check(genuineCustom==count+1,"native exact custom threshold fixture did not include owner");
			const bool expectBulk=genuineCustom>=256;
			std::fprintf(stderr,"CUSTOM_DEPTH_THRESHOLD parts=%d shared=%d custom=%lld bulk=%d\n",
				count,int(shared),(long long)genuineCustom,int(expectBulk));
			for(int v=0;v<4;++v)
			{
				const auto actual=draw(v,e_renderer_STANDARD,e_render_pass_COMBINED,QString("repeat-%1").arg(v));
				check(actual.image==reference[v].image&&actual.order==reference[v].order,
					"native custom depth repeated camera-motion image/order changed");
			}

			if(count==512&&!shared)
			{
				for(IntType renderer:{IntType(e_renderer_STANDARD),IntType(e_renderer_REALISTIC)})
					for(IntType pass:{IntType(e_render_pass_COMBINED),IntType(e_render_pass_DEPTH)})
					{
						draw(2,renderer,pass,"pass-warm");
						const auto a=draw(1,renderer,pass,"pass-old");
						draw(2,renderer,pass,"pass-new-warm");
						const auto b=draw(1,renderer,pass,"pass-new");
						check(a.image==b.image&&a.order==b.order,"native renderer/depth pass changed");
					}
				moveCamera(2);
				auto* owner=lookup(cameraSave);
				render_update_depth_list(owner->id);
				const auto cameraOrder=oracle(owner->render_depth_list);
				obj_timeline* automaticRow=nullptr;
				for(IntType id:nativeList(global::render_list_custom))
				{
					auto* row=ObjTypeOpt(obj_timeline,id);
					if(!(row->render_depth_custom_current>0)){automaticRow=row;break;}
				}
				check(automaticRow&&!owner->render_list_update,"native unchanged owner cache fixture missing");
				const RealType distance=automaticRow->render_sort_distance;
				const RealType sentinel=distance+12345.0;
				automaticRow->render_sort_distance=sentinel;
				render_update_depth_list(owner->id);
				check(automaticRow->render_sort_distance==sentinel&&!owner->render_list_update,
					"native unchanged owner cache unexpectedly rebuilt");
				automaticRow->render_sort_distance=distance;
				check(oracle(owner->render_depth_list)==cameraOrder,"native unchanged owner cache changed exact order");
				std::fprintf(stderr,"CUSTOM_DEPTH_OWNER_CACHE exact unchanged owner passed\n");
				obj_timeline* invalid=nullptr;
				IntType seen=0;
				for(IntType id:nativeList(global::render_list_custom))
				{
					auto* row=ObjTypeOpt(obj_timeline,id);
					if(row->render_depth_custom_current>0&&++seen==300){invalid=row;break;}
				}
				check(invalid&&expectBulk,"native late malformed depth guard fixture unavailable");
				const auto original=invalid->render_depth_current;
				const QVector<VarType> malformedDepths{
					std::numeric_limits<RealType>::infinity(),
					std::numeric_limits<RealType>::quiet_NaN(),
					(IntType(1)<<53)+IntType(1)};
				for(const auto& malformed:malformedDepths)
				{
					invalid->render_depth_current=malformed;
					global::render_list_default_update=true;
					render_update_depth_list(StringType("image"));
					oracle(global::_app->render_depth_list);
				}
				invalid->render_depth_current=original;global::render_list_default_update=true;
				render_update_depth_list(StringType("image"));
				oracle(global::_app->render_depth_list);
				std::fprintf(stderr,"CUSTOM_DEPTH_FALLBACK exact late infinity NaN oversized integer passed\n");
			}
			check(global::_app->history_pos==hp&&global::_app->history_amount==ha,
				"native render depth capture changed history");
			moveCamera(0);
			const auto final=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"save-reference");
			check(final.image==reference[0].image&&final.order==reference[0].order,"native final render depth reference changed");
			check(project_save(scope),"native render depth save failed");
			auto read=[&]{QFile file(project);check(file.open(QIODevice::ReadOnly),"native render depth file read failed");return file.readAll();};
			const auto saved=read();
			check(project_load(scope,StringType(project),true),"native render depth project reopen failed");
			const auto reopenedRows=rows();
			const auto* reopenedSkin=ObjTypeOpt(obj_resource,save_id_find(skinSave).ToInt());
			check(reopenedSkin&&reopenedSkin->ready,"native reopened render depth skin missing");
			for(int p=0;p<count;++p)
				if(p<3||p%64==0)
				{
					auto* row=reopenedRows[p];
					tl_update_render_res(ScopeAny(row->id));
					check(row->render_res_diffuse==reopenedSkin->id&&row->model_part_shape_tex.Size()>0&&
						row->model_part_shape_tex.Value(0)==reopenedSkin->model_texture,"native reopened depth texture missing");
				}
			draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"reopen-warm");
			const auto reopened=draw(0,e_renderer_STANDARD,e_render_pass_COMBINED,"reopened");
			check(reopened.image==final.image&&reopened.order==final.order,"native render depth reopened pixels/order changed");
			check(project_save(scope)&&read()==saved,"native render depth reopened bytes changed");
			project_reset(scope);
		}
		std::fprintf(stderr,"native custom depth exact order camera renderer overlap fallback history reopen passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeCustomDepthSortTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_CUSTOM_DEPTH_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native custom depth startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeCustomDepthSort(scope);project_reset(scope);qApp->exit(0);
		}catch(const QString& error){
			std::fprintf(stderr,"native custom depth failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		}catch(const std::exception& error){
			std::fprintf(stderr,"native custom depth failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	extern bool ModelTreeReloadLookupControl(IntType fileList,IntType owner,const QVector<VarType>& names,bool expectIndexed);

	extern bool PathFollowerControl(const QVector<IntType>& paths,bool expectIndexed,int repeats);

	static void CheckNativePathFollowerFanout(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& msg){if(!ok)throw msg;};
		for(int fixture:{8,16,128,-1})
		{
			project_reset(scope);
			const bool shared=fixture<0;
			const int paths=shared?1:fixture;
			const int perPath=shared?256:(paths==8?2:(paths==16?8:4));
			const int total=paths*perPath;
			QTemporaryDir directory;
			check(directory.isValid(),"native path fixture directory missing");
			const QString project=directory.filePath("path-fanout.miproject");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("path fanout");
			global::_app->project_render_samples=IntType(2);
			auto lookup=[&](const VarType& save){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(save).ToInt());
				check(row,"native path stable timeline missing: "+save.ToStr().QStr());
				return row;
			};
			auto field=[](obj_timeline* row,IntType vid,VarType value){row->value[vid]=value;row->value_default[vid]=value;};
			auto fresh=[&](IntType type,const QString& name){
				auto* row=ObjTypeOpt(obj_timeline,new_tl(type));
				check(row,"native path timeline creation failed");
				row->name=StringType(name);
				return row;
			};
			auto key=[&](obj_timeline* row,IntType frame){
				auto* result=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(row->id),frame));
				check(result,"native path keyframe creation failed");
				row->animated=true;
				return result;
			};
			QVector<VarType> pathSave,pointSave,actorSave,modifierSave;
			QVector<IntType> pathIds,actorIds;
			for(int n=0;n<paths;++n)
			{
				auto* path=fresh(e_tl_type_PATH,QString("path-%1").arg(n));
				pathSave.append(path->save_id);pathIds.append(path->id);
				path->path_closed=(n%2!=0);path->path_smooth=(n%3!=0);
				path->path_shape=StringType("none");path->path_detail=IntType(2);
				const RealType x=(n%16)*24.0,y=(n/16)*24.0;
				field(path,e_value_POS_X,x);field(path,e_value_POS_Y,y);
				key(path,0)->value[e_value_POS_X]=x;
				key(path,8)->value[e_value_POS_X]=x+8+(n%7);
				for(int j=0;j<4;++j)
				{
					auto* pt=fresh(e_tl_type_PATH_POINT,QString("point-%1-%2").arg(n).arg(j));
					pointSave.append(pt->save_id);
					tl_set_parent(ScopeAny(pt->id),path->id);
					const VecType pos=vec3((j==1||j==2)?IntType(16):IntType(0),j>=2?IntType(16):IntType(0),IntType(j%2));
					tl_value_set_vec3(ScopeAny(pt->id),e_value_POS_X,pos);
					tl_value_set_vec3(ScopeAny(pt->id),e_value_POS_X,pos,true);
				}
				path->path_update=true;
			}
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native path cube bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,oldShape=bench->shape_type;
			bench->shape_type=e_shape_type_CUBE;global::_app->bench_tab=e_bench_tab_SHAPE;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE);
			bench->shape_type=oldShape;global::_app->bench_tab=oldTab;global::_app->setting_place_new=oldPlace;
			obj_timeline* first=nullptr;
			for(IntType id:Object::GetAll(ID_obj_timeline))
				if(!before.contains(id))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_CUBE)first=row;
			check(first&&first->temp!=null_,"native path actor cube missing");
			const IntType actorTemp=first->temp.ToInt();
			for(int n=0;n<total;++n)
			{
				auto* row=n==0?first:ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(actorTemp)));
				check(row&&row->type==e_tl_type_CUBE,"native path actor creation failed");
				row->name=StringType(QString("actor-%1").arg(n));
				actorSave.append(row->save_id);actorIds.append(row->id);
				field(row,e_value_POS_X,IntType(0));field(row,e_value_POS_Y,IntType(0));field(row,e_value_POS_Z,IntType(0));
				for(IntType axis=e_value_SCA_X;axis<=e_value_SCA_Z;++axis)field(row,axis,RealType(.25));
				auto* m=fresh(e_tl_type_MODIFIER,QString("follower-%1").arg(n));
				modifierSave.append(m->save_id);
				m->modifier_type=e_modifier_PATH;m->modifier_parent=row->id;
				tl_update(ScopeAny(m->id));tl_set_parent(ScopeAny(m->id),row->id);
				const IntType target=pathIds[n%paths];
				const RealType offset=(n/paths)%4*3.0;
				field(m,e_value_PATH_OBJ,target);field(m,e_value_PATH_OFFSET,offset);
				for(IntType frame:{IntType(0),IntType(8)})
				{
					auto* k=key(m,frame);k->value[e_value_PATH_OBJ]=target;k->value[e_value_PATH_OFFSET]=offset;
				}
				tl_modifier_apply(row->id);
			}
			auto* camera=fresh(e_tl_type_CAMERA,"path camera");
			const VarType cameraSave=camera->save_id;
			field(camera,e_value_POS_X,RealType(8));field(camera,e_value_POS_Y,RealType(-80));field(camera,e_value_POS_Z,RealType(8));
			field(camera,e_value_ROT_X,RealType(0));field(camera,e_value_ROT_Y,RealType(0));field(camera,e_value_ROT_Z,RealType(0));
			field(camera,e_value_CAM_FOV,RealType(45));
			tl_deselect_all();tl_update_list(scope);tl_update_length();project_update_counts();app_update_tl_edit(scope);
			auto update=[&](int frame){
				global::_app->timeline_marker=IntType(frame);
				app_update_animate(scope,false,null_,true);
			};
			auto snapshot=[&]{
				QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);
				auto rowState=[&](obj_timeline* row){
					out<<row->save_id.ToStr().QStr()<<qint64(row->type.ToInt())<<quint8(row->path_follow_update)
						<<quint8(row->path_update)<<quint8(row->update_matrix)<<qint64(row->update_value_flags);
					for(IntType k=0;k<16;++k)out<<double(row->matrix_render.Real(k));
					for(IntType k=0;k<3;++k)out<<double(row->world_pos.Value(k).ToReal());
				};
				for(const auto& save:pathSave)
				{
					auto* row=lookup(save);rowState(row);
					out<<double(row->path_length);
					for(const ArrType* table:{&row->path_table,&row->path_table_matrix})
					{
						out<<qint64(table->Size());
						for(IntType i=0;i<table->Size();++i)
						{
							const auto& point=table->ValueRef(i).Arr();
							out<<qint64(point.Size());
							for(IntType v=0;v<point.Size();++v)out<<double(point.ValueRef(v).ToReal());
						}
					}
				}
				for(const auto& save:pointSave)rowState(lookup(save));
				for(int n=0;n<actorSave.size();++n)
				{
					auto* row=lookup(actorSave[n]);rowState(row);
					const VarType target=row->value.Value(e_value_PATH_OBJ);
					out<<(target==null_?QString():save_id_get(target).ToStr().QStr())
						<<double(row->value.Value(e_value_PATH_OFFSET).ToReal());
					rowState(lookup(modifierSave[n]));
				}
				return bytes;
			};
			auto draw=[&](const QString& label,IntType renderer){
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;
				global::render_active=StringType("image");global::render_view_current=null_;
				global::renderer_current=renderer;global::render_lights=true;
				global::render_particles=false;global::render_effects=false;global::render_background=true;
				global::render_watermark=false;global::render_hidden=false;
				app_update_cameras(renderer,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,lookup(cameraSave)->id,StringType("image"),320,180);
				render_high(scope);const IntType rendered=render_done();
				const QString file=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(file)),"native path frame save failed");
				surface_free(rendered);QImage image(file);
				check(image.size()==QSize(320,180)&&global::cam_from.RealValue(X_)==8&&global::cam_from.RealValue(Y_)==-80,
					"native path camera/frame invalid");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			auto read=[&]{
				QFile file(project);
				check(file.open(QIODevice::ReadOnly),"native path project read failed");
				return file.readAll();
			};
			update(0);update(0);
			check(global::_app->project_use_path_tl_array.Size()==total,"native path authored follower inventory mismatch");
			for(int n=0;n<total;++n)
				check(lookup(actorSave[n])->value.Value(e_value_PATH_OBJ)==pathIds[n%paths],
					"native authored path modifier ineffective");
			for(const auto& save:pathSave)
				check(lookup(save)->path_table.Size()>0&&lookup(save)->path_length>0,"native path spline not constructed");
			const RealType startX=lookup(actorSave.first())->world_pos.Value(X_).ToReal();
			update(8);
			const RealType endX=lookup(actorSave.first())->world_pos.Value(X_).ToReal();
			check(endX!=startX,"native moving path did not move follower");
			update(0);draw("warm",e_renderer_STANDARD);
			const auto visible=draw("reference",e_renderer_STANDARD);
			check(draw("reference-repeat",e_renderer_STANDARD)==visible,"native path reference render unstable");
			if(paths==128)
			{
				for(const auto& save:actorSave)lookup(save)->hide=true;
				const auto hidden=draw("hidden",e_renderer_STANDARD);
				check(hidden!=visible,"native path follower visibility positive failed");
				for(const auto& save:actorSave)lookup(save)->hide=false;
				check(draw("restored",e_renderer_STANDARD)==visible,"native path follower visibility restore failed");
				const ArrType original=global::_app->project_use_path_tl_array;
				check(PathFollowerControl(pathIds,true,2),"native ordered path follower direct oracle failed");
				global::_app->project_use_path_tl_array.Append(actorIds.first());
				global::_app->project_use_path_tl_array.Append(actorIds.first());
				check(PathFollowerControl(pathIds,true,2),"native duplicate path follower order changed");
				const VarType owner=lookup(actorSave.first())->value.Value(e_value_PATH_OBJ);
				lookup(actorSave.first())->value[e_value_PATH_OBJ]=RealType(owner.ToInt());
				check(PathFollowerControl(pathIds,false,2),"native nonplain path owner fallback changed");
				lookup(actorSave.first())->value[e_value_PATH_OBJ]=owner;
				global::_app->project_use_path_tl_array.Append(IntType(-99999));
				check(PathFollowerControl(pathIds,false,2),"native dangling path follower fallback changed");
				global::_app->project_use_path_tl_array=original;
				std::fprintf(stderr,"PATH_FOLLOWER_DIRECT duplicate order nonplain dangling exact\n");
			}
			history_clear(scope);tl_deselect_all();
			check(project_save(scope),"native path baseline save failed");
			const QByteArray baseline=read();
			const IntType historyAmount=global::_app->history_amount,historyPos=global::_app->history_pos;
			const int frames[]={2,7,4,1};
			QVector<QByteArray> referenceStates;
			QVector<QImage> referenceImages;
			for(int trial=0;trial<2;++trial)
			{
				update(0);
				for(int f=0;f<4;++f)
				{
					update(frames[f]);
					const auto state=snapshot();
					const auto image=draw(QString("trial-%1-frame-%2").arg(trial).arg(f),e_renderer_STANDARD);
					if(trial==0){referenceStates.append(state);referenceImages.append(image);}
					else check(state==referenceStates[f]&&image==referenceImages[f],"native path evaluation or captured pixels changed");
				}
				check(global::_app->history_amount==historyAmount&&global::_app->history_pos==historyPos,"native scrub changed history");
			}
			check(PathFollowerControl(pathIds,!shared&&paths>=16,1),"native path single-pass threshold/fallback changed");
			std::fprintf(stderr,"PATH_FOLLOWER_CLEAN fixture=%d exact evaluation render threshold\n",fixture);
			update(0);
			check(project_save(scope)&&read()==baseline,"native path authored project bytes changed by scrubs");
			if(paths==128)
			{
				update(2);draw("realistic-warm-a",e_renderer_REALISTIC);
				const auto a=draw("realistic-a",e_renderer_REALISTIC);
				update(2);draw("realistic-warm-b",e_renderer_REALISTIC);
				check(draw("realistic-b",e_renderer_REALISTIC)==a,"native path realistic render changed");
				QByteArray reassignReference,undoReference,redoReference;
				QImage reassignImage;
				for(int mode:{0,1})
				{
					QFile file(project);
					check(file.open(QIODevice::WriteOnly|QIODevice::Truncate)&&file.write(baseline)==baseline.size(),"native path baseline restore failed");
					file.close();check(project_load(scope,StringType(project),true),"native path baseline re-open failed");
					update(0);history_clear(scope);tl_deselect_all();
					auto* modifier=lookup(modifierSave.first());
					tl_select(ScopeAny(modifier->id));app_update_tl_edit(scope);
					action_tl_frame_path_obj(scope,lookup(pathSave[1])->id);
					update(0);
					check(lookup(actorSave.first())->value.Value(e_value_PATH_OBJ)==lookup(pathSave[1])->id,
						"native path reassignment action did not change owner");
					check(global::_app->history_pos==0&&global::_app->history_amount==1,"native path reassignment history missing");
					const auto authored=snapshot();const auto image=draw(QString("reassign-%1").arg(mode),e_renderer_STANDARD);
					if(mode==0){reassignReference=authored;reassignImage=image;}
					else check(authored==reassignReference&&image==reassignImage,"native reassign state/image changed between repeated native runs");
					action_toolbar_undo(scope);update(0);
					check(global::_app->history_pos==1&&global::_app->history_amount==1&&
						lookup(actorSave.first())->value.Value(e_value_PATH_OBJ)==lookup(pathSave.first())->id,
						"native path owner undo failed");
					const auto undone=snapshot();if(mode==0)undoReference=undone;else check(undone==undoReference,"native path undo differs");
					action_toolbar_redo(scope);update(0);
					check(global::_app->history_pos==0&&global::_app->history_amount==1&&
						lookup(actorSave.first())->value.Value(e_value_PATH_OBJ)==lookup(pathSave[1])->id,
						"native path owner redo failed");
					const auto redone=snapshot();if(mode==0)redoReference=redone;else check(redone==redoReference,"native path redo differs");
					draw("reassign-persist-warm",e_renderer_STANDARD);
					const auto persisted=draw("reassign-persist",e_renderer_STANDARD);
					check(project_save(scope),"native reassignment save failed");
					const auto bytes=read();
					check(project_load(scope,StringType(project),true),"native reassignment reopen failed");
					update(0);draw("reassign-reopen-warm",e_renderer_STANDARD);
					check(snapshot()==redone&&draw("reassign-reopen",e_renderer_STANDARD)==persisted&&project_save(scope)&&read()==bytes,
						"native reassigned path state, render or bytes changed after reopen");
				}
				std::fprintf(stderr,"PATH_FOLLOWER_REASSIGN owner undo redo exact render reopen\n");
			}
			project_reset(scope);
		}
		std::fprintf(stderr,"native path follower fanout exact evaluation render history and reopen passed\n");std::fflush(stderr);
	}

	static bool RunNativePathFollowerFanoutTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_PATH_FOLLOWER_TEST")==1;
		static bool done=false;static QElapsedTimer deadline;
		if(!enabled)return false;if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native path follower startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{ScopeAny scope(global::_app->id);popup_close(scope);project_reset(scope);CheckNativePathFollowerFanout(scope);project_reset(scope);qApp->exit(0);}
		catch(const QString& error){std::fprintf(stderr,"native path follower failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){std::fprintf(stderr,"native path follower failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}

	static void CheckNativeModelTreeReload(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error){if(!ok)throw error;};
		for(int count:{8,128,1024})
		{
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model tree-reload directory missing");
			const QString project=directory.filePath("tree-reload.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("tree-reload");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(220,65,27,255));
			check(texture.save(directory.filePath("rig.png")), "native model tree-reload texture save failed");
			QJsonArray parts;
			for (int p=0; p<count; ++p)
			{
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"position",QJsonArray{(p%8)*3,(p/8)%8*3,0}}};
				if (p<3 || p%128==0)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","tree-reload rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model tree-reload model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==count,"native imported model part count invalid");

			const VarType rootSave=root->save_id,resSave=res->save_id;
			auto lookup=[&](const VarType& id){
				auto* row=ObjTypeOpt(obj_timeline,save_id_find(id).ToInt());
				check(row,"native model tree stable timeline missing");
				return row;
			};
			auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
			check(camera,"native model tree camera missing");
			const VarType cameraSave=camera->save_id;
			auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
			field(camera,e_value_POS_X,7);field(camera,e_value_POS_Y,-80);field(camera,e_value_POS_Z,4);
			field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);field(camera,e_value_CAM_FOV,45);
			auto partAt=[&](obj_timeline* owner,IntType p){
				auto* row=ObjTypeOpt(obj_timeline,DsList(owner->part_list).Value(p).ToInt());
				check(row&&row->part_of==owner->id,"native model tree part ownership missing");
				return row;
			};
			const VarType attachedPartSave=partAt(root,0)->save_id,keyPartSave=partAt(root,1)->save_id,removedPartSave=partAt(root,2)->save_id;
			QHash<QString,QString> originalIds;
			for(IntType p=0;p<count;++p)
			{
				const auto* row=partAt(root,p);
				originalIds.insert(row->model_part_name.ToStr().QStr(),row->save_id.ToStr().QStr());
			}
			auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(partAt(root,1)->id),IntType(4)));
			check(key,"native model reload authored keyframe missing");
			const IntType attachmentId=new_tl(e_tl_type_FOLDER);
			auto* attachment=ObjTypeOpt(obj_timeline,attachmentId);
			check(attachment,"native model reload attachment missing");
			attachment->name=StringType("authored attachment");
			tl_set_parent(ScopeAny(attachmentId),partAt(root,0)->id);
			const VarType attachmentSave=attachment->save_id;
			auto update=[&]{
				tl_deselect_all();tl_update_list(scope);project_update_counts();
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
				tl_update_matrix(scope);
			};
			auto state=[&](bool stableIds){
				auto* owner=lookup(rootSave);
				QByteArray bytes;QDataStream out(&bytes,QIODevice::WriteOnly);
				auto name=[&](IntType id){
					if(id==global::_app->id)return QString("app");
					if(id==owner->id)return QString("root");
					const auto* row=ObjTypeOpt(obj_timeline,id);
					check(row,"native model tree parent/list child missing");
					return row->part_of==owner->id?row->model_part_name.ToStr().QStr():row->name.ToStr().QStr();
				};
				auto identity=[&](obj_timeline* row){
					out<<row->model_part_name.ToStr().QStr()<<row->name.ToStr().QStr()<<qint64(row->type.ToInt());
					if(stableIds)out<<row->save_id.ToStr().QStr();
				};
				out<<qint64(ds_list_size(owner->part_list));
				for(IntType p=0;p<ds_list_size(owner->part_list);++p)identity(partAt(owner,p));
				QVector<obj_timeline*> rows;
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&(row->part_of==owner->id||row==owner||row->save_id==attachmentSave))
						rows.append(row);
				std::sort(rows.begin(),rows.end(),[&](const auto* a,const auto* b){
					return name(a->id)<name(b->id);
				});
				out<<qint64(rows.size());
				for(auto* row:rows)
				{
					identity(row);out<<name(row->parent.ToInt())<<quint8(row->lock_bend>0)<<quint8(row->part_mixing_shapes);
					const auto* modelPart=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
					out<<quint8(modelPart!=nullptr);
					if(modelPart)out<<modelPart->name.ToStr().QStr();
					out<<qint64(ds_list_size(row->tree_list));
					for(IntType p=0;p<ds_list_size(row->tree_list);++p)out<<name(DsList(row->tree_list).Value(p).ToInt());
					for(int k=0;k<16;++k)out<<double(row->matrix_render.Real(k));
					for(int k=0;k<3;++k)out<<double(row->world_pos.Value(k).ToReal());
					out<<qint64(ds_list_size(row->keyframe_list));
					for(IntType p=0;p<ds_list_size(row->keyframe_list);++p)
					{
						const auto* k=ObjTypeOpt(obj_keyframe,DsList(row->keyframe_list).Value(p).ToInt());
						check(k,"native model tree authored key missing");
						out<<double(k->position);
						for(IntType v=0;v<3;++v)out<<double(k->value.Value(e_value_POS_X+v).ToReal());
					}
				}
				return bytes;
			};
			auto draw=[&](const QString& label){
				const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
				const IntType oldView=global::render_view_current;
				global::_app->project_render_pass=e_render_pass_COMBINED;global::render_active=StringType("image");
				global::render_view_current=null_;global::renderer_current=e_renderer_STANDARD;
				global::render_lights=true;global::render_particles=false;global::render_effects=false;
				global::render_background=true;global::render_watermark=false;global::render_hidden=false;
				auto* owner=lookup(rootSave);
				const IntType skin=save_id_find(skinSave).ToInt();
				const auto* loadedSkin=ObjTypeOpt(obj_resource,skin);
				check(loadedSkin&&loadedSkin->ready&&sprite_exists(loadedSkin->model_texture),"native model tree skin unavailable");
				int shapes=0;
				for(IntType p=0;p<ds_list_size(owner->part_list);++p)
				{
					auto* row=partAt(owner,p);
					const auto* part=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
					if(!part||part->shape_list==null_||ds_list_size(part->shape_list)==0)continue;
					tl_update_render_res(ScopeAny(row->id));
					const auto shape=DsList(part->shape_list).Value(0).ToInt();
					const auto* vb=FindVertexBuffer(DsMap(row->model_shape_vbuffer_map).Value(shape).ToInt());
					check(row->render_res_diffuse==skin&&row->model_part_shape_tex.Size()>0&&
						row->model_part_shape_tex.Value(0)==loadedSkin->model_texture&&vb&&vb->completed&&vb->numVertices>0,
						"native model reload actual shape geometry/skin missing");
					++shapes;
				}
				check(shapes>0,"native model reload render geometry empty");
				app_update_cameras(e_renderer_STANDARD,false);
				const IntType surf=surface_require(null_,320,180);
				render_start(scope,surf,lookup(cameraSave)->id,StringType("image"),320,180);
				render_high(scope);const IntType rendered=render_done();
				const QString path=directory.filePath(label+".png");
				check(surface_save(rendered,StringType(path)),"native model reload rendering failed");
				surface_free(rendered);QImage image(path);
				check(image.size()==QSize(320,180)&&global::cam_from.RealValue(X_)==7&&global::cam_from.RealValue(Y_)==-80,
					"native model reload camera/result changed");
				global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			update();
			draw("warm");const auto referenceImage=draw("reference");
			check(draw("reference-repeat")==referenceImage,"native model reload reference was unstable");
			if(count==128)
			{
				action_tl_hide(scope,root->id);
				const auto hidden=draw("hidden");
				check(hidden!=referenceImage&&draw("hidden-repeat")==hidden,"native model reload visible geometry control failed");
				action_tl_hide(scope,root->id);
				check(draw("visible-restored")==referenceImage,"native model reload visibility restore changed image");
				const IntType fileList=model->file_part_list;
				QVector<VarType> names;
				for(IntType p=0;p<count;++p)
					names.append(idVar(DsList(fileList).Value(p),name));
				names.append(StringType("absent-part"));names.append(IntType(17));
				check(ModelTreeReloadLookupControl(fileList,root->id,names,true),
					"native model tree indexed lookup direct oracle failed");
				auto* first=ObjTypeOpt(obj_model_part,DsList(fileList).Value(0).ToInt());
				auto* second=ObjTypeOpt(obj_model_part,DsList(fileList).Value(1).ToInt());
				auto* firstRow=partAt(root,0);auto* secondRow=partAt(root,1);
				const VarType fileName=second->name,rowName=secondRow->model_part_name;
				second->name=first->name;secondRow->model_part_name=firstRow->model_part_name;
				check(ModelTreeReloadLookupControl(fileList,root->id,names,true),
					"native model tree duplicate first-wins oracle failed");
				second->name=IntType(17);secondRow->model_part_name=IntType(17);
				check(ModelTreeReloadLookupControl(fileList,root->id,names,false),
					"native model tree malformed name fallback oracle failed");
				second->name=fileName;secondRow->model_part_name=rowName;
				std::fprintf(stderr,"MODEL_TREE_RELOAD_LOOKUP_CONTROL duplicate missing malformed exact\n");
			}
			history_clear(scope);tl_deselect_all();
			const auto referenceState=state(true);
			check(project_save(scope),"native model tree baseline save failed");
			auto read=[&](const QString& path){QFile file(path);check(file.open(QIODevice::ReadOnly),"native model reload file read failed");return file.readAll();};
			auto write=[&](const QString& path,const QByteArray& data){QFile file(path);check(file.open(QIODevice::WriteOnly|QIODevice::Truncate)&&file.write(data)==data.size(),"native model reload file write failed");};
			const QByteArray baseline=read(project),source=read(modelPath);
			auto reload=[&](){
				const IntType id=save_id_find(resSave).ToInt();
				auto* resource=ObjTypeOpt(obj_resource,id);
				check(resource&&resource->ready,"native actual reload resource unavailable");
				global::res_edit=id;
				const IntType pos=global::_app->history_pos,amount=global::_app->history_amount;
				check(pos==0&&amount==0,"native model reload history was not empty before trial");
				action_res_reload(scope);
				check(resource==ObjTypeOpt(obj_resource,id)&&resource->save_id==resSave&&resource->ready,
					"native actual resource reload identity changed");
				check(global::_app->history_pos==0&&global::_app->history_amount==1,
					QString("native model reload history expected (pos=0,amount=1), actual (%1,%2)")
						.arg(global::_app->history_pos).arg(global::_app->history_amount));
				const auto* entry=ObjTypeOpt(obj_history,global::_app->history.Value(0).ToInt());
				check(entry&&entry->script==ID_action_res_reload&&entry->save_res_edit==resSave,
					"native model reload wrong history action/resource");
			};
			for(int trial=0;trial<2;++trial)
			{
				history_clear(scope);
				reload();
				check(state(true)==referenceState,"native identical model reload changed IDs hierarchy transforms or authored state");
				check(draw(QString("trial-%1").arg(trial))==referenceImage,"native model reload actual image changed");
				const VarType entry=global::_app->history.Value(0);
				action_toolbar_undo(scope);
				check(global::_app->history_pos==1&&global::_app->history_amount==1&&global::_app->history.Value(0)==entry&&state(true)==referenceState,
					"native unchanged model reload undo changed history or state");
				action_toolbar_redo(scope);
				check(global::_app->history_pos==0&&global::_app->history_amount==1&&global::_app->history.Value(0)==entry&&state(true)==referenceState,
					"native unchanged model reload redo changed history or state");
				check(project_save(scope)&&read(project)==baseline&&read(modelPath)==source,
					"native identical model reload changed canonical project/source bytes");
			}
			check(project_load(scope,StringType(project),true),"native unchanged model reload reopen failed");
			update();
			draw("reopen-warm");
			check(state(true)==referenceState&&draw("reopen")==referenceImage&&project_save(scope)&&read(project)==baseline,
				"native unchanged model reload reopen changed authored state image or bytes");
			std::fprintf(stderr,"MODEL_TREE_RELOAD_CLEAN parts=%d exact history render reopen\n",count);
			if(count==128)
			{
				QJsonArray changed;
				for(int p=count-1;p>=0;--p)if(p!=1&&p!=2)changed.append(parts[p]);
				changed.append(QJsonObject{{"name","new-joint"},{"position",QJsonArray{12,0,0}},
					{"shapes",QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}}}});
				const auto changedJson=QJsonDocument(QJsonObject{{"name","tree-reload rig"},{"texture","rig.png"},
					{"texture_size",QJsonArray{64,64}},{"parts",changed}}).toJson(QJsonDocument::Compact);
				QByteArray changedReference,undoReference,redoReference;
				QImage changedImage;
				for(int mode:{0,1})
				{
					write(modelPath,source);write(project,baseline);
					check(project_load(scope,StringType(project),true),"native model changed fixture baseline reopen failed");
					update();
					check(state(true)==referenceState,"native changed fixture original model state changed");
					write(modelPath,changedJson);
					history_clear(scope);
					reload();
					auto* owner=lookup(rootSave);
					check(ds_list_size(owner->part_list)==count-1,"native model changed file part count mismatch");
					check(lookup(keyPartSave)->model_part==null_&&ds_list_size(lookup(keyPartSave)->keyframe_list)==1,
						"native removed animated part lost authored keyframe");
					check(save_id_find(removedPartSave)==null_,"native removed unused model part survived");
					check(lookup(attachmentSave)->parent==lookup(attachedPartSave)->id,
						"native attached child no longer belongs to retained original part");
					bool added=false;
					for(IntType p=0;p<ds_list_size(owner->part_list);++p)
					{
						const auto* row=partAt(owner,p);
						const auto name=row->model_part_name.ToStr().QStr();
						if(name=="new-joint"){added=true;check(!row->save_id.ToStr().QStr().isEmpty(),"native new model part missing stable ID");}
						else check(originalIds.value(name)==row->save_id.ToStr().QStr(),"native retained model part stable ID changed");
					}
					check(added,"native model changed reload missing newly authored part");
					const auto authored=state(false);const auto image=draw(QString("changed-%1").arg(mode));
					check(image!=referenceImage,"native changed model actual render positive control failed");
					if(mode==0){changedReference=authored;changedImage=image;}
					else check(authored==changedReference&&image==changedImage,"native model changed reload repeat state/render differs");
					const VarType historyEntry=global::_app->history.Value(0);
					check(global::_app->history_pos==0&&global::_app->history_amount==1,"native changed model reload history missing");
					action_toolbar_undo(scope);
					check(global::_app->history_pos==1&&global::_app->history_amount==1&&global::_app->history.Value(0)==historyEntry,
						"native changed model reload undo missing or replaced history entry");
					const auto undone=state(false);
					if(mode==0)undoReference=undone;else check(undone==undoReference,"native changed reload undo repeat differs");
					action_toolbar_redo(scope);
					check(global::_app->history_pos==0&&global::_app->history_amount==1&&global::_app->history.Value(0)==historyEntry,
						"native changed model reload redo missing or replaced history entry");
					const auto redone=state(false);
					if(mode==0)redoReference=redone;else check(redone==redoReference,"native changed reload redo repeat differs");
					const auto beforePersist=state(false);
					const auto persistedImage=draw(QString("changed-persisted-%1").arg(mode));
					check(project_save(scope),"native changed model project save failed");
					const auto data=read(project);
					check(project_load(scope,StringType(project),true),"native changed model project reopen failed");
					update();
					draw("changed-reopen-warm");
					check(state(false)==beforePersist&&draw("changed-reopen")==persistedImage&&project_save(scope)&&read(project)==data,
						"native changed model reload persisted state/image/bytes changed");
				}
				std::fprintf(stderr,"MODEL_TREE_RELOAD_CHANGED add remove reorder animated attachment history render reopen exact\n");
			}
			project_reset(scope);
		}
		std::fprintf(stderr,"native model tree reload exact lookup identities transforms render history reopen passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeModelTreeReloadTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_MODEL_TREE_RELOAD_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native model tree reload startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeModelTreeReload(scope);project_reset(scope);qApp->exit(0);
		}catch(const QString& error){
			std::fprintf(stderr,"native model tree reload failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		}catch(const std::exception& error){
			std::fprintf(stderr,"native model tree reload failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeModelRebind(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		for (int count : {8,128,1024})
		{
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "native model rebind directory missing");
			const QString project=directory.filePath("rebind.miproject");
			const QString modelPath=directory.filePath("rig.mimodel");
			global::_app->project_folder=StringType(directory.path());
			global::_app->project_file=StringType(project);
			global::_app->project_name=StringType("rebind");
			QImage texture(64,64,QImage::Format_RGBA8888);
			texture.fill(QColor(220,65,27,255));
			check(texture.save(directory.filePath("rig.png")), "native model rebind texture save failed");
			QJsonArray parts;
			for (int p=0; p<count; ++p)
			{
				QJsonObject part{{"name",QString("joint-%1").arg(p)},{"position",QJsonArray{(p%8)*3,(p/8)%8*3,0}}};
				if (p<3)
					part["shapes"]=QJsonArray{QJsonObject{{"type","block"},{"from",QJsonArray{0,0,0}},
						{"to",QJsonArray{8,8,8}},{"uv",QJsonArray{0,0}}}};
				parts.append(part);
			}
			QFile f(modelPath);
			const auto json=QJsonDocument(QJsonObject{{"name","rebind rig"},{"texture","rig.png"},
				{"texture_size",QJsonArray{64,64}},{"parts",parts}}).toJson(QJsonDocument::Compact);
			check(f.open(QIODevice::WriteOnly)&&f.write(json)==json.size(), "native model rebind model save failed");
			f.close();
			const IntType resId=new_res(scope,StringType(modelPath),e_res_type_MODEL);
			auto* res=ObjTypeOpt(obj_resource,resId);
			check(res, "native model resource creation failed");
			res->loaded=true;
			res_load(ScopeAny(resId));
			project_reset_loaded(scope);
			const IntType skinId=new_res(scope,StringType(directory.filePath("rig.png")),e_res_type_SKIN);
			auto* skin=ObjTypeOpt(obj_resource,skinId);
			check(skin,"native model skin resource creation failed");
			skin->loaded=true;
			res_load(ScopeAny(skinId));
			project_reset_loaded(scope);
			check(skin->ready&&skin->model_texture!=null_&&sprite_exists(skin->model_texture),
				"native imported diffuse skin texture missing");
			const VarType skinSave=skin->save_id;
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"native model bench missing");
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,
				oldModel=bench->model,oldType=bench->type,oldTex=bench->model_tex;
			const VarType embedded=res_get_model_texture(ScopeAny(resId),StringType("rig.png"));
			std::fprintf(stderr,"native model texture model_res=%lld model_ready=%d embedded=%lld skin_res=%lld skin_texture=%lld previous_bench_tex=%lld\n",
				(long long)resId,int(res->ready),(long long)embedded.ToInt(),
				(long long)skinId,(long long)skin->model_texture,(long long)oldTex.ToInt());
			std::fflush(stderr);
			const auto before=Object::GetAll(ID_obj_timeline);
			global::_app->bench_tab=e_bench_tab_MODEL;
			global::_app->setting_place_new=false;
			bench->type=e_temp_type_MODEL;
			action_bench_model(scope,resId);
			action_bench_model_tex(scope,skinId);
			check(bench->model==resId&&bench->model_tex==skinId,"native bench model texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model=oldModel;
			bench->type=oldType;
			bench->model_tex=oldTex;
			obj_timeline* root=nullptr;
			for (IntType id:Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL)
						root=tl;
			check(root && root->part_list!=null_,"native imported model root missing");
			const IntType tempId=root->temp;
			auto* temp=ObjTypeOpt(obj_template,tempId);
			check(temp && temp->model_file!=null_ && temp->model_tex==skinId,
				"native imported model template or authored skin override missing");
			auto* model=ObjTypeOpt(obj_model_file,temp->model_file.ToInt());
			check(model && ds_list_size(model->file_part_list)==count,"native imported model part count invalid");
			const IntType secondId=temp_animate(ScopeAny(tempId));
			auto* second=ObjTypeOpt(obj_timeline,secondId);
			check(second && second->temp==tempId,"second native rig does not share template");
			check(ds_list_size(root->part_list)==count && ds_list_size(second->part_list)==count,
				"native timeline part counts invalid");
			second->value_default[e_value_POS_X]=IntType(20);
			second->value[e_value_POS_X]=IntType(20);
			tl_deselect_all();
			tl_update_list(scope);
			app_update_tl_edit(scope);
			project_update_counts();

			QVector<obj_timeline*> rows;
			QVector<IntType> modelParts;
			for (IntType i=0;i<count;++i)
			{
				modelParts.append(DsList(model->file_part_list).Value(i).ToInt());
				for (auto* rig:{root,second})
				{
					auto* row=ObjTypeOpt(obj_timeline,DsList(rig->part_list).Value(i).ToInt());
					check(row && row->temp==tempId,"native rig part lost template");
					rows.append(row);
				}
			}
			auto snapshot=[&]{
				QVector<IntType> result;
				for (auto* row:rows)
					result.append(row->model_part.ToInt());
				return result;
			};
			auto poison=[&]{
				for (auto* row:rows)
					row->model_part=modelParts.last();
			};
			auto restoreList=[&](bool reversed){
				ds_list_clear(model->file_part_list);
				for(int i=0;i<count;++i)
					ds_list_add({model->file_part_list,modelParts[reversed?count-1-i:i]});
			};
			auto rebind=[&] { temp_update_model_timeline_parts(ScopeAny(tempId)); };
			QVector<IntType> expected;
			for(int i=0;i<count;++i)
				expected << modelParts[i] << modelParts[i];
			for(bool reversed:{false,true})
			{
				restoreList(reversed);
				poison();
				rebind();
				check(snapshot()==expected,"native unique model rebind changed binding IDs");
			}
			restoreList(false);
			auto* first=ObjTypeOpt(obj_model_part,modelParts[0]);
			auto* other=ObjTypeOpt(obj_model_part,modelParts[1]);
			check(first&&other,"native duplicate fixture missing");
			const VarType oldName=other->name,oldQuery=rows[2]->model_part_name;
			other->name=first->name;
			rows[2]->model_part_name=StringType("absent-joint");
			for(bool reversed:{false,true})
			{
				restoreList(reversed);
				auto duplicate=expected;
				duplicate[0]=duplicate[1]=reversed?modelParts[1]:modelParts[0];
				duplicate[2]=duplicate[3]=modelParts.last();
				poison();
				rebind();
				check(snapshot()==duplicate,"native model first-wins or missing binding changed");
			}
			other->name=IntType(17);rows[2]->model_part_name=IntType(17);
			auto numeric=expected;
			numeric[3]=modelParts.last();
			poison();
			rebind();
			check(snapshot()==numeric,"native model nonstring comparison fallback changed");
			other->name=oldName;rows[2]->model_part_name=oldQuery;restoreList(false);
			poison();
			rebind();
			check(snapshot()==expected,"native restored model binding changed");

			if(count==128 || count==1024)
			{
				auto state=[&]{
					QMap<QString,QByteArray> result;
					for(IntType id:Object::GetAll(ID_obj_timeline))
					{
						const auto* tl=ObjTypeOpt(obj_timeline,id);
						if(!tl||tl->type!=e_tl_type_MODEL_PART) continue;
						const auto* part=ObjTypeOpt(obj_model_part,tl->model_part.ToInt());
						check(part&&part->name==tl->model_part_name&&tl->matrix.IsMatrix()&&tl->world_pos.IsVec(),
							"native model stable part binding/transform invalid");
						QByteArray bytes=part->name.ToStr().ToUtf8();
						bytes.append('\0');
						for(const auto& x:tl->matrix.Mat().matrix.m)
						{
							check(std::isfinite(x),"native model matrix nonfinite");
							bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
						}
						const auto& p=tl->world_pos.Vec();
						for(const auto x:{p.x,p.y,p.z,p.w})
							bytes.append(reinterpret_cast<const char*>(&x),sizeof x);
						result.insert(tl->save_id.ToStr().QStr(),bytes);
					}
					check(result.size()==2*count,"native model stable part inventory changed");
					return result;
				};
				auto update=[&]{
					for(IntType id:Object::GetAll(ID_obj_timeline))
						if(auto* tl=ObjTypeOpt(obj_timeline,id))tl->update_matrix=true;
					tl_update_matrix(scope);
				};
				VarType cameraSave=null_;
				if(count==128)
				{
					auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
					check(camera,"native model framing camera missing");
					camera->name=StringType("rebind camera");
					cameraSave=camera->save_id;
					auto field=[&](IntType vid,RealType v){camera->value_default[vid]=v;camera->value[vid]=v;};
					field(e_value_POS_X,17);field(e_value_POS_Y,-80);field(e_value_POS_Z,4);
					field(e_value_ROT_X,0);field(e_value_ROT_Y,0);field(e_value_ROT_Z,0);
					field(e_value_CAM_FOV,45);
					tl_update_list(scope);
					project_update_counts();
				}
				auto draw=[&](QString label){
					const IntType cameraId=save_id_find(cameraSave).ToInt();
					check(ObjTypeOpt(obj_timeline,cameraId),"native saved framing camera missing");
					int readyShapes=0;
					for(IntType id:Object::GetAll(ID_obj_timeline))
					{
						auto* tl=ObjTypeOpt(obj_timeline,id);
						if(!tl||tl->type!=e_tl_type_MODEL_PART)continue;
						const auto* part=ObjTypeOpt(obj_model_part,tl->model_part.ToInt());
						if(!part||part->shape_list==null_||ds_list_size(part->shape_list)==0)continue;
						const IntType previous=tl->model_part_shape_tex.Size();
						tl_update_render_res(ScopeAny(id));
						const IntType current=tl->model_part_shape_tex.Size();
						const IntType tex=tl->model_part_shape_tex.Value(0).ToInt();
						std::fprintf(stderr,"native model frame %s part=%s textures=%lld/%lld tex=%lld diffuse=%lld hidden=%d\n",
							qPrintable(label),qPrintable(tl->model_part_name.ToStr().QStr()),(long long)previous,(long long)current,
							(long long)tex,(long long)tl->render_res_diffuse.ToInt(),int(tl->hide>0));
						std::fflush(stderr);
						const IntType authoredSkin=save_id_find(skinSave).ToInt();
						const auto* loadedSkin=ObjTypeOpt(obj_resource,authoredSkin);
						check(loadedSkin&&loadedSkin->ready&&loadedSkin->model_texture!=null_&&
							tl->render_res_diffuse==authoredSkin&&current==ds_list_size(part->shape_list)&&
							tex==loadedSkin->model_texture&&sprite_exists(tex),
							"native model diffuse shape texture does not match authored imported skin");
						++readyShapes;
					}
					check(readyShapes==6,"native render fixture lost imported textured shapes");
					const VarType savedActive=global::render_active;
					const IntType savedView=global::render_view_current;
					global::render_active=StringType("image");
					global::render_view_current=null_;
					const IntType surf=surface_require(null_,128,128);
					global::renderer_current=e_renderer_STANDARD;
					global::render_lights=true;
					global::render_particles=false;
					global::render_effects=false;
					global::render_background=true;
					global::render_watermark=false;
					global::render_hidden=false;
					app_update_cameras(e_renderer_STANDARD,false);
					render_start(scope,surf,cameraId,StringType("image"),IntType(128),IntType(128));
					render_high(scope);
					const IntType rendered=render_done();
					check(global::cam_from.RealValue(X_)==17&&global::cam_from.RealValue(Y_)==-80&&
						global::cam_from.RealValue(Z_)==4&&global::cam_to.RealValue(Y_)>global::cam_from.RealValue(Y_),
						"native framing camera pose/direction invalid");
					const auto center=point3D_project(point3D(IntType(17),IntType(4),IntType(4)),
						global::view_proj_matrix,IntType(128),IntType(128));
					check(!global::point3D_project_error&&center.RealValue(X_)>0&&center.RealValue(X_)<128&&
						center.RealValue(Y_)>0&&center.RealValue(Y_)<128,"native model center outside explicit framing camera");
					std::fprintf(stderr,"native model frame %s camera=(%.6f %.6f %.6f) to=(%.6f %.6f %.6f) center=(%.6f %.6f) world_passes=%lld\n",
						qPrintable(label),global::cam_from.RealValue(X_),global::cam_from.RealValue(Y_),global::cam_from.RealValue(Z_),
						global::cam_to.RealValue(X_),global::cam_to.RealValue(Y_),global::cam_to.RealValue(Z_),
						center.RealValue(X_),center.RealValue(Y_),(long long)global::render_world_count);
					global::render_active=savedActive;
					global::render_view_current=savedView;
					const QString path=directory.filePath(label+".png");
					check(surface_save(rendered,StringType(path)),"native model render save failed");
					surface_free(rendered);
					const QImage image(path);
					check(image.size()==QSize(128,128),"native model render invalid dimensions");
					const auto rgba=image.convertToFormat(QImage::Format_RGBA8888);
					QCryptographicHash hash(QCryptographicHash::Sha256);
					QSet<QRgb> colors;
					for(int y=0;y<rgba.height();++y)
					{
						hash.addData(reinterpret_cast<const char*>(rgba.constScanLine(y)),rgba.width()*4);
						for(int x=0;x<rgba.width();++x)colors.insert(rgba.pixel(x,y));
					}
					std::fprintf(stderr,"native model frame %s colors=%d center=%08x sha=%s\n",
						qPrintable(label),colors.size(),unsigned(rgba.pixel(64,64)),hash.result().toHex().constData());
					std::fflush(stderr);
					return rgba;
				};
				auto read=[&]{
					QFile file(project); check(file.open(QIODevice::ReadOnly),"native rebind project file missing");
					return file.readAll();
				};
				update();
				const auto originalState=state();
				QImage image;
				if(count==128)
				{
					auto visibility=[&](bool hidden){
						check(bool(root->hide>0)==hidden && bool(second->hide>0)==hidden,
							"native model root visibility action did not apply");
						int shapes=0, vertices=0;
						for(int i=0;i<rows.size();++i)
						{
							const auto* row=rows[i];
							check(bool(row->hide>0)==hidden,"native model child visibility action did not apply");
							if(i>=6)continue;
							const auto* part=ObjTypeOpt(obj_model_part,row->model_part.ToInt());
							check(part&&part->shape_list!=null_&&ds_list_size(part->shape_list)==1,
								"native imported visible model part lacks shape");
							const IntType shape=DsList(part->shape_list).Value(0).ToInt();
							const auto* vb=FindVertexBuffer(DsMap(row->model_shape_vbuffer_map).Value(shape).ToInt());
							check(vb&&vb->completed&&vb->numVertices>0&&vb->numIndices>0,
								"native imported visible part vertex buffer missing");
							++shapes;vertices+=vb->numVertices;
							check(bool(tl_get_render_visible(ScopeAny(row->id))>0)!=hidden,
								"native model part render visibility did not follow authored child hide");
							std::fprintf(stderr,"native model visibility part=%s hidden=%d vertices=%lld indices=%lld world=(%.6f %.6f %.6f)\n",
								qPrintable(row->model_part_name.ToStr().QStr()),int(hidden),
								(long long)vb->numVertices,(long long)vb->numIndices,
								row->world_pos.Value(X_).ToReal(),row->world_pos.Value(Y_).ToReal(),row->world_pos.Value(Z_).ToReal());
						}
						check(shapes==6&&vertices>0,"native model visible geometry missing");
						std::fflush(stderr);
					};
					auto difference=[&](const QImage& a,const QImage& b,const char* phase){
						int pixels=0;
						for(int y=0;y<a.height();++y)
							for(int x=0;x<a.width();++x)
								if(a.pixel(x,y)!=b.pixel(x,y))++pixels;
						std::fprintf(stderr,"native model visibility %s differing_pixels=%d\n",phase,pixels);
						std::fflush(stderr);
						return pixels;
					};
					draw("warm");
					image=draw("before");
					check(draw("repeat")==image,"native model baseline render unstable");
					visibility(false);
					action_tl_hide(scope,root->id);
					action_tl_hide(scope,second->id);
					visibility(true);
					const auto hidden=draw("hidden");
					check(draw("hidden-repeat")==hidden,"native hidden model render unstable");
					check(difference(image,hidden,"hidden-control")>0&&hidden!=image,"native imported model not visible");
					action_tl_hide(scope,root->id);
					action_tl_hide(scope,second->id);
					visibility(false);
					const auto restored=draw("restored");
					check(difference(image,restored,"restored-control")==0&&restored==image,
						"native model visibility restore changed pixels");
				}
				poison();rebind();update();
				check(state()==originalState,"native rebind changed actual model transforms");
				if(count==128)check(draw("rebound")==image,"native rebind changed rendered pixels");
				check(project_save(scope),"native model project save failed");
				const auto bytes=read();
				check(project_load(scope,StringType(project),true),"native model reopen failed");
				check(state()==originalState,"native model reopen changed stable bindings/transforms");
				check(project_save(scope)&&read()==bytes,"native model reopen changed saved bytes");
				if(count==128)
				{
					draw("reopened-warm");
					check(draw("reopened")==image&&draw("reopened-repeat")==image,
						"native model reopen changed rendered pixels");
				}
			}
		}
		std::fprintf(stderr,"native model rebind exact bindings transforms render and reopen passed\n");
		std::fflush(stderr);
	}

	static void CheckNativeMinecraftMap(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error){if(!ok)throw error;};
		QTemporaryDir directory;
		check(directory.isValid(),"native map fixture directory missing");
		const QString project=directory.filePath("map.miproject");
		const QString dat=directory.filePath("map_42.dat");
		const QString png=directory.filePath("map-reference.png");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("map fixture");
		global::_app->project_file=StringType(project);
		check(global::minecraft_map_color_array.Size()>=56,"native map palette missing");
		QByteArray colors;
		colors.resize(128*128);
		QImage expected(128,128,QImage::Format_RGBA8888);
		expected.fill(Qt::transparent);
		auto code=[](int x,int y) {
			if(x==0&&y==0)return 6;
			if(x==127&&y==0)return 10;
			if(x==0&&y==127)return 18;
			if(x==127&&y==127)return 50;
			if(y==34&&x>=100&&x<104)return x-100;
			if(x>=1&&x<=7)return (y&(1<<(x-1)))?6:10;
			return 4+(y*13+x*7)%52;
		};
		QSet<QByteArray> rows;
		for(int y=0;y<128;++y)
		{
			for(int x=0;x<128;++x)
			{
				const int c=code(x,y);
				colors[y*128+x]=char(c);
				if(c>3)
					expected.setPixelColor(x,y,GraphicsApiHandler::IntToQColor(global::minecraft_map_color_array.ValueRef(c).ToInt()));
			}
			rows.insert(colors.mid(y*128,128));
		}
		check(rows.size()==128,"native map fixture rows not distinctive");
		QSet<QRgb> corners;
		for(const QPoint& pt:{QPoint(0,0),QPoint(127,0),QPoint(0,127),QPoint(127,127)})
			corners.insert(expected.pixel(pt));
		check(corners.size()==4,"native map palette corners not distinct");
		for(int x=100;x<104;++x)
			check(expected.pixelColor(x,34).alpha()==0,"native map transparent codes fixture incorrect");
		QByteArray nbt;
		QDataStream bytes(&nbt,QIODevice::WriteOnly);
		bytes.setByteOrder(QDataStream::BigEndian);
		auto name=[&](const QByteArray& value){
			bytes<<quint16(value.size());
			if(!value.isEmpty())bytes.writeRawData(value.constData(),value.size());
		};
		auto tag=[&](quint8 type,const QByteArray& key){bytes<<type;name(key);};
		tag(10,"");
		tag(3,"DataVersion");bytes<<qint32(3700);
		tag(10,"data");
		tag(1,"scale");bytes<<qint8(0);
		tag(8,"dimension");name("minecraft:overworld");
		tag(1,"trackingPosition");bytes<<qint8(1);
		tag(1,"unlimitedTracking");bytes<<qint8(0);
		tag(1,"locked");bytes<<qint8(0);
		tag(3,"xCenter");bytes<<qint32(0);
		tag(3,"zCenter");bytes<<qint32(0);
		tag(9,"banners");bytes<<quint8(10)<<qint32(0);
		tag(9,"frames");bytes<<quint8(10)<<qint32(0);
		tag(7,"colors");bytes<<qint32(colors.size());
		check(bytes.writeRawData(colors.constData(),colors.size())==colors.size(),"native NBT byte array write failed");
		bytes<<quint8(0)<<quint8(0);
		check(bytes.status()==QDataStream::Ok&&Gzip::Compress(nbt,dat)&&expected.save(png),"native valid map write failed");
		auto loadResource=[&](const QString& path){
			const IntType id=new_res(scope,StringType(path),e_res_type_TEXTURE);
			auto* res=ObjTypeOpt(obj_resource,id);
			check(res,"native map texture resource missing");
			res->loaded=true;res_load(ScopeAny(id));project_reset_loaded(scope);
			check(res->ready&&sprite_exists(res->texture),"native map texture resource not ready");
			return res;
		};
		auto* mapRes=loadResource(dat);
		auto* referenceRes=loadResource(png);
		const VarType mapSave=mapRes->save_id,refSave=referenceRes->save_id;
		auto pixelDifference=[](const QImage& a,const QImage& b){
			if(a.size()!=b.size())return -1;
			int count=0;
			for(int y=0;y<a.height();++y)
				for(int x=0;x<a.width();++x)
					if(a.pixel(x,y)!=b.pixel(x,y))++count;
			return count;
		};
		auto textureImage=[&](obj_resource* res,const QString& label,const QImage& oracle){
			check(res&&res->ready&&sprite_exists(res->texture),"native saved map texture missing");
			const QString out=directory.filePath(label+".png");
			texture_export(res->texture,StringType(out));
			const QImage actual=QImage(out).convertToFormat(QImage::Format_RGBA8888);
			check(actual.size()==QSize(128,128),"native exported map image dimensions incorrect");
			const Sprite* sprite=nullptr;
			for(auto* item:Sprite::allSprites)
				if(item&&item->id==res->texture){sprite=item;break;}
			check(sprite&&sprite->size==QSize(128,128),"native map sprite frame missing");
			int cpuDifferent=0,firstOpaque=0,lastOpaque=0;
			for(int y=0;y<128;++y)
				for(int x=0;x<128;++x)
				{
					if(sprite->GetPixel(0,QPoint(x,y))!=oracle.pixelColor(x,y))++cpuDifferent;
					if(actual.pixelColor(x,y).alpha()>0){if(y==0)++firstOpaque;if(y==127)++lastOpaque;}
				}
			const int diffExpected=pixelDifference(actual,expected);
			std::fprintf(stderr,"NATIVE_MAP_TEXTURE %s gl=%d first_opaque=%d last_opaque=%d diff_expected=%d cpu_diff=%d corners=%08x,%08x,%08x,%08x\n",
				qPrintable(label),int(IS_OPENGL),firstOpaque,lastOpaque,diffExpected,cpuDifferent,
				actual.pixel(0,0),actual.pixel(127,0),actual.pixel(0,127),actual.pixel(127,127));
			std::fflush(stderr);
			check(cpuDifferent==0&&firstOpaque==128&&lastOpaque==128&&actual==oracle,"native map texture bytes differ from exact expected row/palette/transparency");
			return actual;
		};
		const auto imported=textureImage(mapRes,"map-import",expected);
		const auto refImage=textureImage(referenceRes,"png-import",expected);
		check(refImage==expected,"native reference PNG import changed expected pixels");
		check(imported==expected,"native map must retain all 128 rows");
		auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
		check(bench,"native map surface bench missing");
		auto makeSurface=[&](obj_resource* res){
			const auto before=Object::GetAll(ID_obj_timeline);
			const VarType oldTab=global::_app->bench_tab,oldPlace=global::_app->setting_place_new,oldShape=bench->shape_type,
				oldTex=bench->shape_tex,oldFace=bench->shape_face_camera;
			global::_app->bench_tab=e_bench_tab_SHAPE;
			global::_app->setting_place_new=false;
			bench->shape_type=e_shape_type_SURFACE;
			bench->shape_face_camera=true;
			action_bench_shape_tex(scope,res->id);
			check(bench->shape_tex==res->id,"native map texture selection failed");
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;global::_app->setting_place_new=oldPlace;
			bench->shape_type=oldShape;bench->shape_tex=oldTex;bench->shape_face_camera=oldFace;
			for(IntType id:Object::GetAll(ID_obj_timeline))
				if(!before.contains(id))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SURFACE)
					{
						auto* temp=ObjTypeOpt(obj_template,row->temp.ToInt());
						check(temp&&temp->shape_tex==res->id&&temp->shape_face_camera>0,"native map surface texture binding failed");
						return row;
					}
			throw QString("native map surface missing");
		};
		auto* mapRow=makeSurface(mapRes);
		auto* refRow=makeSurface(referenceRes);
		const VarType mapTlSave=mapRow->save_id,refTlSave=refRow->save_id;
		auto field=[](obj_timeline* row,IntType vid,RealType v){row->value[vid]=v;row->value_default[vid]=v;};
		for(auto* row:{mapRow,refRow})
		{
			field(row,e_value_POS_X,0);field(row,e_value_POS_Y,0);field(row,e_value_POS_Z,16);
			field(row,e_value_ROT_X,0);field(row,e_value_ROT_Y,0);field(row,e_value_ROT_Z,0);
		}
		auto* camera=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
		check(camera,"native map camera missing");
		const VarType cameraSave=camera->save_id;
		field(camera,e_value_POS_X,0);field(camera,e_value_POS_Y,-40);field(camera,e_value_POS_Z,16);
		field(camera,e_value_ROT_X,0);field(camera,e_value_ROT_Y,0);field(camera,e_value_ROT_Z,0);
		field(camera,e_value_CAM_FOV,45);
		tl_deselect_all();tl_update_list(scope);project_update_counts();
		for(IntType id:Object::GetAll(ID_obj_timeline))
			if(auto* row=ObjTypeOpt(obj_timeline,id))row->update_matrix=true;
		tl_update_matrix(scope);
		auto findTimeline=[&](const VarType& saved){
			auto* row=ObjTypeOpt(obj_timeline,save_id_find(saved).ToInt());
			check(row,"native map timeline save ID missing");
			return row;
		};
		auto checkBinding=[&](const VarType& rowId,const VarType& resId){
			auto* row=findTimeline(rowId);
			auto* temp=ObjTypeOpt(obj_template,row->temp.ToInt());
			auto* res=ObjTypeOpt(obj_resource,save_id_find(resId).ToInt());
			check(temp&&res&&temp->shape_tex==res->id&&temp->shape_face_camera>0,"native map saved surface binding changed");
			const VarType texObj=temp_get_shape_texobj(ScopeAny(temp->id),row->value_inherit.ValueRef(e_value_TEXTURE_OBJ));
			const auto* vb=FindVertexBuffer(temp->shape_vbuffer.ToInt());
			check(texObj==res->id&&temp_get_shape_tex(texObj)==res->texture&&vb&&vb->completed&&vb->numVertices>0&&vb->numIndices>0,
				"native map renderer material or geometry binding missing");
			std::fprintf(stderr,"NATIVE_MAP_GEOMETRY timeline=%lld texture=%lld vertices=%lld indices=%lld world=(%.6f %.6f %.6f)\n",
				(long long)row->id,(long long)res->texture.ToInt(),(long long)vb->numVertices,(long long)vb->numIndices,
				row->world_pos.Value(X_).ToReal(),row->world_pos.Value(Y_).ToReal(),row->world_pos.Value(Z_).ToReal());
			std::fflush(stderr);
		};
		auto draw=[&](int visible,const QString& label){
			auto* a=findTimeline(mapTlSave);auto* b=findTimeline(refTlSave);
			a->hide=visible!=1;b->hide=visible!=2;
			render_world_changed();
			const VarType oldPass=global::_app->project_render_pass,oldActive=global::render_active;
			const IntType oldView=global::render_view_current;
			global::_app->project_render_pass=e_render_pass_COMBINED;
			global::render_active=StringType("image");global::render_view_current=null_;
			global::renderer_current=e_renderer_STANDARD;global::render_lights=true;global::render_particles=false;
			global::render_effects=false;global::render_background=true;global::render_watermark=false;global::render_hidden=false;
			app_update_cameras(e_renderer_STANDARD,false);
			const IntType surf=surface_require(null_,512,512);
			render_start(scope,surf,findTimeline(cameraSave)->id,StringType("image"),512,512);
			render_high(scope);
			const IntType rendered=render_done();
			const QString path=directory.filePath(label+".png");
			check(surface_save(rendered,StringType(path)),"native map scene render failed");
			surface_free(rendered);
			QImage image(path);
			check(image.size()==QSize(512,512),"native map scene render dimensions changed");
			check(bool(a->render_visible>0)==(visible==1)&&bool(b->render_visible>0)==(visible==2),"native map surface visibility mismatch");
			global::_app->project_render_pass=oldPass;global::render_active=oldActive;global::render_view_current=oldView;
			return image.convertToFormat(QImage::Format_RGBA8888);
		};
		draw(1,"map-warm");
		const auto mapRender=draw(1,"map-ref");
		check(draw(1,"map-repeat")==mapRender,"native map scene baseline unstable");
		draw(2,"reference-warm");
		const auto pngRender=draw(2,"reference-ref");
		check(draw(2,"reference-repeat")==pngRender,"native reference scene baseline unstable");
		draw(0,"hidden-warm");
		const auto hidden=draw(0,"hidden");
		check(draw(0,"hidden-repeat")==hidden,"native map hidden scene baseline unstable");
		const int mapVisible=pixelDifference(mapRender,hidden),pngVisible=pixelDifference(pngRender,hidden),
			renderDifference=pixelDifference(mapRender,pngRender);
		std::fprintf(stderr,"NATIVE_MAP_RENDER gl=%d map_visible=%d png_visible=%d map_reference_diff=%d\n",
			int(IS_OPENGL),mapVisible,pngVisible,renderDifference);
		std::fflush(stderr);
		check(mapVisible>0&&pngVisible>0,"native map surface render positive control failed");
		check(renderDifference==0,"native map rendering differs from equivalent PNG texture");
		check(draw(1,"map-restored")==mapRender,"native map scene restore changed pixels");
		checkBinding(mapTlSave,mapSave);checkBinding(refTlSave,refSave);
		auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"native map file read failed");return f.readAll();};
		const QByteArray datBytes=read(dat);
		check(project_save(scope),"native map project save failed");
		const QByteArray projectBytes=read(project);
		check(project_load(scope,StringType(project),true),"native map project reopen failed");
		checkBinding(mapTlSave,mapSave);checkBinding(refTlSave,refSave);
		check(textureImage(ObjTypeOpt(obj_resource,save_id_find(mapSave).ToInt()),"map-reopened",expected)==imported,
			"native map reopen changed imported texture");
		check(textureImage(ObjTypeOpt(obj_resource,save_id_find(refSave).ToInt()),"png-reopened",expected)==refImage,
			"native map reopen changed PNG reference");
		draw(1,"reopen-warm");
		check(draw(1,"map-reopen")==mapRender&&draw(1,"map-reopen-repeat")==mapRender,"native map scene reopen changed pixels");
		draw(2,"png-reopen-warm");
		check(draw(2,"png-reopen")==pngRender&&draw(2,"png-reopen-repeat")==pngRender,"native PNG scene reopen changed pixels");
		check(draw(1,"map-final")==mapRender,"native map visible state restore changed pixels");
		check(project_save(scope)&&read(project)==projectBytes&&read(dat)==datBytes,"native map reopen changed original project or NBT bytes");
		std::fprintf(stderr,"native minecraft map exact row palette alpha render save reopen passed gl=%d\n",int(IS_OPENGL));
		std::fflush(stderr);
	}

	static bool RunNativeMinecraftMapTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_MAP_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native map startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try{
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeMinecraftMap(scope);project_reset(scope);qApp->exit(0);
		}catch(const QString& error){
			std::fprintf(stderr,"native minecraft map failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		}catch(const std::exception& error){
			std::fprintf(stderr,"native minecraft map failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeModelRebindTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_MODEL_REBIND_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if(!enabled)return false;
		if(done)return true;
		if(!deadline.isValid())deadline.start();
		if(deadline.elapsed()>90000){done=true;std::fprintf(stderr,"native model rebind startup timeout\n");qApp->exit(1);return true;}
		if(!global::_app||!Region::loader||load_active()||global::_app->window_state!=""||global::mc_res==null_||!World::preview)return true;
		auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if(!mc||!mc->ready)return true;
		done=true;
		try {
			ScopeAny scope(global::_app->id);
			popup_close(scope);project_reset(scope);CheckNativeModelRebind(scope);project_reset(scope);
			CheckNativePoseDefer(scope);project_reset(scope);CheckNativePosePartIndex(scope);project_reset(scope);qApp->exit(0);
		} catch(const QString& error) {
			std::fprintf(stderr,"native model rebind failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);
		} catch(const std::exception& error) {
			std::fprintf(stderr,"native model rebind failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeKeyframeMoveTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_KEYFRAME_MOVE_TEST") == 1;
		static bool done = false;
		static QElapsedTimer deadline;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
		{
			done = true;
			std::fprintf(stderr, "native keyframe move startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		done = true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeKeyframeMove(scope);
			project_reset(scope);
			CheckNativeKeyframeStartIndex(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native keyframe move failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "native keyframe move failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeKeyframePaste(ScopeAny appScope)
	{
		struct Key
		{
			IntType id, position;
			QVector<VarType> values;
		};
		const IntType a = new_tl(e_tl_type_CAMERA);
		const IntType b = new_tl(e_tl_type_CAMERA);
		const IntType c = new_tl(e_tl_type_CAMERA);
		obj_timeline* ta = ObjTypeOpt(obj_timeline, a);
		obj_timeline* tb = ObjTypeOpt(obj_timeline, b);
		obj_timeline* tc = ObjTypeOpt(obj_timeline, c);
		if (!ta || !tb || !tc || ds_list_size(ta->keyframe_list) ||
			ds_list_size(tb->keyframe_list) || ds_list_size(tc->keyframe_list))
			throw QString("native paste fixture creation failed");

		auto snapshot = [&](obj_keyframe* key)
		{
			Key result{key->id, key->position.ToInt(), {}};
			result.values.reserve(e_value_amount);
			for (IntType v = 0; v < e_value_amount; v++)
				result.values.append(tl_value_get_save_id(v, key->value.Value(v)));
			return result;
		};
		QVector<IntType> originals;
		auto create = [&](IntType timeline, const QVector<IntType>& positions, IntType offset)
		{
			QVector<Key> keys;
			for (IntType i = 0; i < positions.size(); i++)
			{
				const IntType id = tl_keyframe_add(ScopeAny(timeline), positions[i]);
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
				if (!key || key->position.ToReal() != positions[i])
					throw QString("native paste fixture insertion failed");
				key->value[e_value_POS_X] = offset + i * 10;
				key->value[e_value_POS_Z] = offset - i * 7;
				if (timeline == a && (i == 1 || i == 2))
				{
					ChannelCurves::Set curves{};
					curves[0] = ChannelCurves::Bezier{.25, double(i - 1), .75, double(i - 1)};
					curves[5] = ChannelCurves::Bezier{.1, .2, .9, .8};
					key->value[e_value_CHANNEL_CURVES] = StringType(ChannelCurves::Encode(curves));
				}
				keys.append(snapshot(key));
				originals.append(id);
			}
			return keys;
		};
		const QVector<Key> af = create(a, {0, 4, 8, 12}, 20);
		const QVector<Key> bf = create(b, {0, 6, 12}, 100);
		const QVector<Key> cf = create(c, {0, 2, 5}, 200);
		Key firstPaste = af[1], secondPaste = af[2];
		firstPaste.id = secondPaste.id = null_;
		firstPaste.position = 7;
		secondPaste.position = 10;
		const QVector<Key> pasted{bf[0], bf[1], firstPaste, secondPaste, bf[2]};

		tl_update_list(appScope);
		tl_update_values(ScopeAny(a));
		tl_update_values(ScopeAny(b));
		tl_update_values(ScopeAny(c));
		tl_update_matrix(appScope);
		app_update_tl_edit(appScope);
		project_update_counts();

		auto check = [&](IntType timeline, const QVector<Key>& expected, const char* phase, const char* name)
		{
			obj_timeline* target = ObjTypeOpt(obj_timeline, timeline);
			List* list = target ? FindList(target->keyframe_list) : nullptr;
			if (!list || list->vec.size() != expected.size())
				throw QString("%1: %2 expected %3 keyframes, got %4").arg(phase)
					.arg(name).arg(expected.size()).arg(list ? list->vec.size() : -1);
			QVector<IntType> newIds;
			for (int i = 0; i < expected.size(); i++)
			{
				IntType id = list->vec[i].value.ToInt();
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
				const Key& wanted = expected[i];
				if (!key || key->position.ToReal() != wanted.position ||
					(wanted.id != null_ && wanted.id != id) ||
					(wanted.id == null_ && (originals.contains(id) || newIds.contains(id))))
					throw QString("%1: %2 keyframe %3 identity/position mismatch").arg(phase).arg(name).arg(i);
				for (IntType v = 0; v < e_value_amount; v++)
					if (tl_value_get_save_id(v, key->value.Value(v)) != wanted.values[v])
						throw QString("%1: %2 keyframe %3 value %4 mismatch").arg(phase).arg(name).arg(i).arg(qint64(v));
				if (wanted.id == null_)
					newIds.append(id);
			}
			return newIds;
		};
		auto verify = [&](const QVector<Key>& expectedB, const char* phase)
		{
			check(a, af, phase, "source");
			check(c, cf, phase, "unrelated");
			return check(b, expectedB, phase, "destination");
		};
		auto select = [&](IntType timeline, IntType keyframe = null_)
		{
			tl_deselect_all();
			if (keyframe != null_)
				tl_keyframe_select(keyframe);
			else if (timeline != null_)
				tl_select(ScopeAny(timeline));
			app_update_tl_edit(appScope);
		};
		auto restoredSelection = [&]()
		{
			if (ta->selected || !tb->selected || tc->selected)
				throw QString("native paste undo did not restore original destination selection");
			for (IntType id : originals)
				if (ObjTypeOpt(obj_keyframe, id)->selected)
					throw QString("native paste undo changed original keyframe selection");
		};
		auto deleted = [&](const QVector<IntType>& ids)
		{
			for (IntType id : ids)
				if (instance_exists(id))
					throw QString("native paste undo left pasted keyframe object alive");
		};

		verify(bf, "initial");
		tl_deselect_all();
		tl_keyframe_select(af[1].id);
		tl_keyframe_select(af[2].id);
		app_update_tl_edit(appScope);
		tl_keyframes_copy(appScope);
		if (global::_app->copy_kf_amount != 2)
			throw QString("native paste fixture copy count mismatch");

		select(b);
		action_tl_keyframes_paste(appScope, IntType(6));
		const QVector<IntType> firstIds = verify(pasted, "paste collision");
		if (firstIds.size() != 2)
			throw QString("native paste fixture expected two new keyframes");

		select(c);
		action_toolbar_undo(appScope);
		verify(bf, "undo after selecting unrelated timeline");
		deleted(firstIds);
		restoredSelection();

		select(null_);
		action_toolbar_redo(appScope);
		const QVector<IntType> redoIds = verify(pasted, "redo after deselection");
		if (redoIds.size() != 2)
			throw QString("native paste redo expected two new keyframes");

		ChannelCurves::Set editedCurves{};
		if (!ChannelCurves::Decode(ObjTypeOpt(obj_keyframe, redoIds[0])->value.Value(e_value_CHANNEL_CURVES).ToStr().QStr(), editedCurves))
			throw QString("native pasted independent curve decode failed");
		editedCurves[0] = ChannelCurves::Bezier{.25, .4, .75, .4};
		const StringType editedValue(ChannelCurves::Encode(editedCurves));
		QVector<Key> edited = pasted;
		edited[2].values[e_value_CHANNEL_CURVES] = editedValue;

		select(b, redoIds[0]);
		global::_app->timeline_marker = pasted[2].position;
		tl_value_set_start(appScope, null_, false);
		tl_value_set(appScope, e_value_CHANNEL_CURVES, editedValue, false);
		tl_value_set_done();
		if (verify(edited, "native independent curve edit on pasted key") != redoIds)
			throw QString("native pasted curve edit replaced destination keyframes");

		select(c);
		action_toolbar_undo(appScope);
		if (verify(pasted, "native undo independent pasted curve edit") != redoIds)
			throw QString("native pasted curve undo replaced destination keyframes");

		select(c, cf[1].id);
		action_toolbar_undo(appScope);
		verify(bf, "undo after selecting unrelated keyframe");
		deleted(redoIds);
		restoredSelection();
		std::fprintf(stderr, "native keyframe paste history and collision checks passed\n");
		std::fflush(stderr);
	}


	static void CheckNativeKeyframeCut(ScopeAny appScope)
	{
		struct Key
		{
			IntType id, frame;
			QVector<VarType> values;
		};
		const IntType a = new_tl(e_tl_type_CAMERA);
		const IntType b = new_tl(e_tl_type_CAMERA);
		const IntType c = new_tl(e_tl_type_CAMERA);
		auto* ta = ObjTypeOpt(obj_timeline, a);
		auto* tb = ObjTypeOpt(obj_timeline, b);
		auto* tc = ObjTypeOpt(obj_timeline, c);
		if (!ta || !tb || !tc)
			throw QString("native cut fixture timeline creation failed");
		ta->animated = true;
		tb->animated = true;
		tc->animated = true;
		auto capture = [](obj_keyframe* key) {
			Key record{key->id, key->position.ToInt(), {}};
			record.values.reserve(e_value_amount);
			for (IntType v = 0; v < e_value_amount; ++v)
				record.values.append(tl_value_get_save_id(v, key->value.Value(v)));
			return record;
		};
		auto create = [&](IntType tl, const QVector<IntType>& frames, IntType offset) {
			QVector<Key> result;
			for (int n = 0; n < frames.size(); ++n)
			{
				const IntType id = tl_keyframe_add(ScopeAny(tl), frames[n]);
				auto* key = ObjTypeOpt(obj_keyframe, id);
				if (!key)
					throw QString("native cut fixture key creation failed");
				key->value[e_value_POS_X] = offset + n * 7;
				key->value[e_value_ROT_Z] = offset + n * 3;
				ChannelCurves::Set curves{};
				curves[0] = ChannelCurves::Bezier{.25, double(n) / 4.0, .75, double(n) / 4.0};
				key->value[e_value_CHANNEL_CURVES] = StringType(ChannelCurves::Encode(curves));
				result.append(capture(key));
			}
			return result;
		};
		const QVector<Key> originalA = create(a, {0,4,8,12}, 10);
		const QVector<Key> originalB = create(b, {0,6,10}, 40);
		const QVector<Key> originalC = create(c, {0,3,9}, 70);
		const QVector<IntType> cutIds{originalA[1].id, originalA[2].id, originalB[1].id};
		const QVector<Key> remainingA{originalA[0], originalA[3]}, remainingB{originalB[0], originalB[2]};
		auto restoredA = originalA;
		auto restoredB = originalB;
		restoredA[1].id = restoredA[2].id = restoredB[1].id = null_;
		tl_update_list(appScope);
		tl_update_values(ScopeAny(a));
		tl_update_values(ScopeAny(b));
		tl_update_values(ScopeAny(c));
		tl_update_matrix(appScope);
		app_update_tl_edit(appScope);
		auto check = [&](obj_timeline* tl, const QVector<Key>& expected, const char* phase, const char* name) {
			List* list = FindList(tl->keyframe_list);
			if (!list || list->vec.size() != expected.size())
				throw QString("%1: track %2 expected %3 keys got %4").arg(phase).arg(name)
					.arg(expected.size()).arg(list ? list->vec.size() : -1);
			QVector<IntType> found;
			for (int n = 0; n < expected.size(); ++n)
			{
				const Key& wanted = expected[n];
				const IntType id = list->vec[n].value.ToInt();
				auto* key = ObjTypeOpt(obj_keyframe, id);
				if (!key || key->position.ToReal() != wanted.frame ||
					(wanted.id != null_ && wanted.id != id) ||
					(wanted.id == null_ && cutIds.contains(id)))
					throw QString("%1: track %2 native cut identity or frame mismatch").arg(phase).arg(name);
				for (IntType v = 0; v < e_value_amount; ++v)
					if (tl_value_get_save_id(v, key->value.Value(v)) != wanted.values[v])
						throw QString("%1: track %2 native cut authored value %3 mismatch").arg(phase).arg(name).arg(qint64(v));
				found.append(id);
			}
			return found;
		};
		auto verify = [&](bool cut, const char* phase) {
			const QVector<IntType> idsA = check(ta, cut ? remainingA : restoredA, phase, "a");
			const QVector<IntType> idsB = check(tb, cut ? remainingB : restoredB, phase, "b");
			check(tc, originalC, phase, "c");
			if (!cut)
				return QVector<IntType>{idsA[1], idsA[2], idsB[1]};
			return QVector<IntType>{};
		};
		auto deleted = [&](const QVector<IntType>& ids) {
			for (IntType id : ids)
				if (instance_exists(id))
					throw QString("native cut redo left removed key object alive");
		};
		auto clipboard = [&]() {
			QVector<VarType> values;
			values.append(global::_app->copy_kf_amount);
			for (IntType k = 0; k < global::_app->copy_kf_amount; ++k)
			{
				values.append(global::_app->copy_kf_tl_save_id.Value(k));
				values.append(global::_app->copy_kf_pos.Value(k));
				for (IntType v = 0; v < e_value_amount; ++v)
					values.append(global::_app->copy_kf_value.Value(k).Value(v));
			}
			return values;
		};
		tl_deselect_all();
		tl_keyframe_select(originalA[1].id);
		tl_keyframe_select(originalA[2].id);
		tl_keyframe_select(originalB[1].id);
		app_update_tl_edit(appScope);
		action_tl_keyframes_cut(appScope);
		verify(true, "native initial cut");
		deleted({originalA[1].id, originalA[2].id, originalB[1].id});
		if (global::_app->copy_kf_amount != 3)
			throw QString("native initial cut clipboard count mismatch");
		action_toolbar_undo(appScope);
		auto restored = verify(false, "native cut undo");
		tl_deselect_all();
		tl_keyframe_select(originalC[1].id);
		app_update_tl_edit(appScope);
		tl_keyframes_copy(appScope);
		const auto otherClipboard = clipboard();
		if (global::_app->copy_kf_amount != 1)
			throw QString("native unrelated clipboard count mismatch");
		action_toolbar_redo(appScope);
		verify(true, "native cut redo unrelated selection");
		deleted(restored);
		if (clipboard() != otherClipboard)
			throw QString("native cut redo overwrote the clipboard");
		action_toolbar_undo(appScope);
		restored = verify(false, "native cut repeated undo");
		tl_deselect_all();
		app_update_tl_edit(appScope);
		action_toolbar_redo(appScope);
		verify(true, "native cut redo after deselection");
		deleted(restored);
		if (clipboard() != otherClipboard)
			throw QString("native cut second redo overwrote the clipboard");
		action_toolbar_undo(appScope);
		verify(false, "native cut final undo");
		std::fprintf(stderr, "native cut undo redo preserves exact keys, curves, unrelated selection targets and clipboard\n");
		std::fflush(stderr);
	}

	static void CheckNativeDistortionHistory(ScopeAny appScope)
	{
		const IntType a = new_tl(e_tl_type_CAMERA);
		const IntType b = new_tl(e_tl_type_CAMERA);
		auto* camera = ObjTypeOpt(obj_timeline, a);
		auto* other = ObjTypeOpt(obj_timeline, b);
		if (!camera || !other)
			throw QString("native distortion fixture timeline creation failed");
		camera->animated = true;
		other->animated = true;
		const IntType id = tl_keyframe_add(ScopeAny(a), 4);
		const IntType otherId = tl_keyframe_add(ScopeAny(b), 4);
		auto* key = ObjTypeOpt(obj_keyframe, id);
		auto* otherKey = ObjTypeOpt(obj_keyframe, otherId);
		if (!key || !otherKey)
			throw QString("native distortion fixture key creation failed");
		key->value[e_value_CAM_FX_DISTORT_AMOUNT] = .125;
		key->value[e_value_CAM_FX_DISTORT_ZOOM_AMOUNT] = 1.0;
		otherKey->value[e_value_CAM_FX_DISTORT_AMOUNT] = .375;
		otherKey->value[e_value_CAM_FX_DISTORT_ZOOM_AMOUNT] = 2.0;
		tl_update_list(appScope);
		global::_app->timeline_marker = 4;
		tl_update_values(ScopeAny(a));
		tl_update_values(ScopeAny(b));
		tl_update_matrix(appScope);
		tl_deselect_all();
		tl_keyframe_select(id);
		app_update_tl_edit(appScope);
		auto capture = [](obj_keyframe* k) {
			QVector<VarType> values;
			values.reserve(e_value_amount);
			for (IntType v = 0; v < e_value_amount; ++v)
				values.append(tl_value_get_save_id(v, k->value.Value(v)));
			return values;
		};
		const auto initial = capture(key);
		const auto unrelated = capture(otherKey);
		auto amount = initial;
		amount[e_value_CAM_FX_DISTORT_AMOUNT] = .5;
		auto final = amount;
		final[e_value_CAM_FX_DISTORT_ZOOM_AMOUNT] = 1.5;
		auto verify = [&](const QVector<VarType>& expected, const char* phase) {
			if (ObjTypeOpt(obj_keyframe, id) != key || ObjTypeOpt(obj_keyframe, otherId) != otherKey ||
				key->position.ToReal() != 4 || otherKey->position.ToReal() != 4 ||
				capture(key) != expected || capture(otherKey) != unrelated)
				throw QString("native distortion history: %1").arg(phase);
		};
		action_tl_frame_cam_fx_distort_amount(appScope, 25, false);
		action_tl_frame_cam_fx_distort_amount(appScope, 50, false);
		verify(amount, "distortion amount edit mismatch");
		action_tl_frame_cam_fx_distort_zoom_amount(appScope, 125, false);
		action_tl_frame_cam_fx_distort_zoom_amount(appScope, 150, false);
		verify(final, "distortion zoom edit mismatch");
		std::fprintf(stderr, "native distortion amount and zoom authored before history verified\n");
		std::fflush(stderr);
		tl_deselect_all();
		tl_keyframe_select(otherId);
		app_update_tl_edit(appScope);
		action_toolbar_undo(appScope);
		verify(amount, "zoom undo changed the wrong history value");
		action_toolbar_undo(appScope);
		verify(initial, "amount undo failed");
		action_toolbar_redo(appScope);
		verify(amount, "amount redo failed");
		action_toolbar_redo(appScope);
		verify(final, "zoom redo failed");
		std::fprintf(stderr, "native distortion amount and zoom undo redo preserve independent channels and unrelated camera\n");
		std::fflush(stderr);
	}

	static void CheckNativeTimelineRemoveHistory(ScopeAny appScope)
	{
		const IntType a = new_tl(e_tl_type_FOLDER);
		const IntType child = new_tl(e_tl_type_CAMERA);
		const IntType b = new_tl(e_tl_type_CAMERA);
		const IntType c = new_tl(e_tl_type_CAMERA);
		if (!ObjTypeOpt(obj_timeline, a) || !ObjTypeOpt(obj_timeline, child) ||
			!ObjTypeOpt(obj_timeline, b) || !ObjTypeOpt(obj_timeline, c))
			throw QString("native remove fixture creation failed");
		tl_set_parent(ScopeAny(child), a);
		const QVector<IntType> ids{a, child, b, c};
		QVector<VarType> saves;
		QVector<QVector<VarType>> values;
		QVector<IntType> keyIds;
		for (int i = 0; i < ids.size(); ++i)
		{
			auto* tl = ObjTypeOpt(obj_timeline, ids[i]);
			tl->name = StringType(QString("remove fixture %1").arg(i));
			tl->animated = true;
			const IntType keyId = tl_keyframe_add(ScopeAny(ids[i]), 5);
			auto* key = ObjTypeOpt(obj_keyframe, keyId);
			if (!key)
				throw QString("native remove fixture key creation failed");
			key->value[e_value_POS_X] = 16 + i * 4;
			key->value[e_value_ROT_Z] = 30 + i * 10;
			ChannelCurves::Set curves{};
			curves[0] = ChannelCurves::Bezier{.25, double(i) / 4.0, .75, double(i) / 4.0};
			key->value[e_value_CHANNEL_CURVES] = StringType(ChannelCurves::Encode(curves));
			QVector<VarType> authored;
			for (IntType v = 0; v < e_value_amount; ++v)
				authored.append(tl_value_get_save_id(v, key->value.Value(v)));
			saves.append(tl->save_id);
			values.append(authored);
			keyIds.append(keyId);
		}
		tl_update_list(appScope);
		tl_update_length();
		tl_update_matrix(appScope);
		auto select = [&](const QVector<int>& rows) {
			tl_deselect_all();
			for (int i : rows)
				tl_select(ScopeAny(save_id_find(saves[i])));
			app_update_tl_edit(appScope);
		};
		auto verify = [&](const QVector<int>& removed, const char* phase) {
			for (int i = 0; i < saves.size(); ++i)
			{
				const IntType id = save_id_find(saves[i]);
				if (removed.contains(i))
				{
					if (id != null_)
						throw QString("native timeline remove %1: expected target %2 removed").arg(phase).arg(i);
					continue;
				}
				auto* tl = ObjTypeOpt(obj_timeline, id);
				if (!tl || (i == 3 && id != ids[i]) ||
					tl->name.ToStr().QStr() != QString("remove fixture %1").arg(i) ||
					(i == 1 && tl->parent != save_id_find(saves[0])))
					throw QString("native timeline remove %1: surviving target %2 or parent changed").arg(phase).arg(i);
				List* list = FindList(tl->keyframe_list);
				if (!list || list->vec.size() != 1)
					throw QString("native timeline remove %1: key count changed").arg(phase);
				const IntType kid = list->vec[0].value.ToInt();
				auto* key = ObjTypeOpt(obj_keyframe, kid);
				if (!key || key->position.ToReal() != 5 || (i == 3 && kid != keyIds[i]))
					throw QString("native timeline remove %1: key identity or frame changed").arg(phase);
				for (IntType v = 0; v < e_value_amount; ++v)
					if (tl_value_get_save_id(v, key->value.Value(v)) != values[i][v])
						throw QString("native timeline remove %1: authored value changed").arg(phase);
			}
		};
		global::list_item_value = null_;
		select({0, 2});
		action_tl_remove(appScope);
		verify({0,1,2}, "initial group");
		action_toolbar_undo(appScope);
		verify({}, "group undo");
		std::fprintf(stderr, "native timeline remove initial group and exact subtree undo verified\n");
		std::fflush(stderr);
		select({3});
		action_toolbar_redo(appScope);
		verify({0,1,2}, "group redo after unrelated selection");
		action_toolbar_undo(appScope);
		verify({}, "group second undo");
		select({});
		action_toolbar_redo(appScope);
		verify({0,1,2}, "group redo after deselection");
		action_toolbar_undo(appScope);
		verify({}, "group final undo");
		select({3});
		global::list_item_value = save_id_find(saves[0]);
		action_tl_remove(appScope);
		global::list_item_value = null_;
		verify({0,1}, "initial unselected context target");
		action_toolbar_undo(appScope);
		verify({}, "context undo");
		select({0,3});
		action_toolbar_redo(appScope);
		verify({0,1}, "context redo changed selection");
		action_toolbar_undo(appScope);
		verify({}, "context final undo");
		std::fprintf(stderr, "native timeline remove redo preserves exact group and context subtree targets, unrelated camera and keyframes\n");
		std::fflush(stderr);
	}

	static void CheckNativeParticleSpriteHistory(ScopeAny appScope)
	{
		auto* temp = new obj_template;
		temp->type = e_temp_type_PARTICLE_SPAWNER;
		const IntType ptype = temp_particles_type_add(ScopeAny(temp->id));
		auto* particle = ObjTypeOpt(obj_particle_type, ptype);
		if (!particle || save_id_find(particle->save_id) != ptype)
			throw QString("native particle history fixture creation failed");
		global::obj_edit = temp->id;
		global::temp_edit = temp->id;
		global::ptype_edit = ptype;
		particle->scale = 1.0;
		particle->scale_add = .125;
		particle->sprite_angle = 15;
		particle->sprite_angle_add = 5;
		auto capture = [&]() {
			return QVector<VarType>{particle->scale, particle->scale_add, particle->sprite_angle, particle->sprite_angle_add};
		};
		const auto initial = capture();
		auto scale = initial;
		scale[0] = 2.0;
		auto angle = scale;
		angle[2] = 45;
		auto scaleAdd = angle;
		scaleAdd[1] = .25;
		auto angleAdd = scaleAdd;
		angleAdd[3] = 20;
		auto verify = [&](const QVector<VarType>& expected, const char* phase) {
			if (ObjTypeOpt(obj_particle_type, ptype) != particle || global::ptype_edit != ptype ||
				particle->creator != temp->id || capture() != expected)
				throw QString("native particle sprite history: %1").arg(phase);
		};
		action_lib_pc_type_scale(appScope, 2.0, false);
		verify(scale, "scale edit failed");
		action_lib_pc_type_sprite_angle(appScope, 30, false);
		action_lib_pc_type_sprite_angle(appScope, 45, false);
		verify(angle, "sprite angle edit failed");
		std::fprintf(stderr, "native particle initial scale and sprite angle edits verified\n");
		std::fflush(stderr);
		action_toolbar_undo(appScope);
		verify(scale, "sprite angle undo changed scale instead");
		action_toolbar_undo(appScope);
		verify(initial, "scale undo failed");
		action_toolbar_redo(appScope);
		verify(scale, "scale redo failed");
		action_toolbar_redo(appScope);
		verify(angle, "sprite angle redo failed");
		action_lib_pc_type_scale_add(appScope, .25, false);
		verify(scaleAdd, "scale add edit failed");
		action_lib_pc_type_sprite_angle_add(appScope, 10, false);
		action_lib_pc_type_sprite_angle_add(appScope, 20, false);
		verify(angleAdd, "sprite angle add edit failed");
		action_toolbar_undo(appScope);
		verify(scaleAdd, "sprite angle add undo changed scale add instead");
		action_toolbar_undo(appScope);
		verify(angle, "scale add undo failed");
		action_toolbar_redo(appScope);
		verify(scaleAdd, "scale add redo failed");
		action_toolbar_redo(appScope);
		verify(angleAdd, "sprite angle add redo failed");
		std::fprintf(stderr, "native particle sprite angle and spin undo redo preserve scale and scale growth\n");
		std::fflush(stderr);
	}

	static void CheckNativeParticlePathHistory(ScopeAny appScope)
	{
		const IntType a = new_tl(e_tl_type_PATH);
		const IntType b = new_tl(e_tl_type_PATH);
		auto* first = ObjTypeOpt(obj_timeline, a);
		auto* second = ObjTypeOpt(obj_timeline, b);
		auto* spawner = new obj_template;
		spawner->type = e_temp_type_PARTICLE_SPAWNER;
		const IntType ptype = temp_particles_type_add(ScopeAny(spawner->id));
		auto* particle = ObjTypeOpt(obj_particle_type, ptype);
		if (!first || !second || !particle || first->type != e_tl_type_PATH || second->type != e_tl_type_PATH ||
			save_id_find(first->save_id) != a || save_id_find(second->save_id) != b ||
			save_id_find(spawner->save_id) != spawner->id || save_id_find(particle->save_id) != ptype)
			throw QString("native particle path fixture creation failed");
		global::obj_edit = spawner->id;
		global::temp_edit = spawner->id;
		global::ptype_edit = ptype;
		spawner->pc_spawn_region_path = null_;
		const VarType particleTemplate = particle->temp;
		if (particleTemplate == null_)
			throw QString("native particle path fixture missing particle template");
		const VarType spriteTex = particle->sprite_tex;
		const VarType firstSave = first->save_id, secondSave = second->save_id;
		auto verify = [&](IntType expected, const char* phase) {
			if (spawner->pc_spawn_region_path != expected || particle->temp != particleTemplate ||
				particle->sprite_tex != spriteTex || global::ptype_edit != ptype ||
				ObjTypeOpt(obj_particle_type, ptype) != particle || particle->creator != spawner->id ||
				save_id_find(firstSave) != a || save_id_find(secondSave) != b)
				throw QString("native particle path history: %1").arg(phase);
		};
		action_lib_pc_spawn_region_path(appScope, a);
		verify(a, "initial path selection failed");
		action_lib_pc_spawn_region_path(appScope, b);
		verify(b, "second path selection failed");
		std::fprintf(stderr, "native particle spawn paths A and B authored before history verified\n");
		std::fflush(stderr);
		action_toolbar_undo(appScope);
		verify(a, "undo did not restore path without changing particle template");
		action_toolbar_undo(appScope);
		verify(null_, "undo first path failed");
		action_toolbar_redo(appScope);
		verify(a, "redo first path failed");
		action_toolbar_redo(appScope);
		verify(b, "redo second path failed");
		action_lib_pc_spawn_region_path(appScope, null_);
		verify(null_, "clear path failed");
		action_toolbar_undo(appScope);
		verify(b, "undo clear path failed");
		action_toolbar_undo(appScope);
		verify(a, "undo second path failed");
		action_toolbar_undo(appScope);
		verify(null_, "undo first path failed");
		action_toolbar_redo(appScope);
		verify(a, "redo initial path failed");
		action_toolbar_redo(appScope);
		verify(b, "redo second path failed");
		action_toolbar_redo(appScope);
		verify(null_, "redo clear path failed");
		std::fprintf(stderr, "native particle spawn path undo redo preserves path selection, clear and separate particle template\n");
		std::fflush(stderr);
	}

	static void CheckNativeParticleTypeHistory(ScopeAny appScope)
	{
		auto* spawner = new obj_template;
		spawner->type = e_temp_type_PARTICLE_SPAWNER;
		const IntType a = temp_particles_type_add(ScopeAny(spawner->id));
		const IntType b = temp_particles_type_add(ScopeAny(spawner->id));
		auto* first = ObjTypeOpt(obj_particle_type, a);
		auto* second = ObjTypeOpt(obj_particle_type, b);
		if (!first || !second || a == b || save_id_find(first->save_id) != a || save_id_find(second->save_id) != b)
			throw QString("native particle type fixture creation failed");
		global::obj_edit = spawner->id;
		global::temp_edit = spawner->id;
		first->scale = 1;
		second->scale = 4;
		first->sprite_angle = 15;
		second->sprite_angle = 45;
		const VarType firstSprite = first->temp, secondSprite = second->temp;
		auto verify = [&](RealType expectedA, RealType expectedB, const char* phase) {
			if (first->scale.ToReal() != expectedA || second->scale.ToReal() != expectedB ||
				first->sprite_angle != 15 || second->sprite_angle != 45 ||
				first->temp != firstSprite || second->temp != secondSprite ||
				ObjTypeOpt(obj_particle_type, a) != first || ObjTypeOpt(obj_particle_type, b) != second ||
				first->creator != spawner->id || second->creator != spawner->id)
				throw QString("native particle type history: %1").arg(phase);
		};
		global::ptype_edit = a;
		action_lib_pc_type_scale(appScope, 2, false);
		action_lib_pc_type_scale(appScope, 3, false);
		verify(3, 4, "first emitter scale edits failed");
		global::ptype_edit = b;
		action_lib_pc_type_scale(appScope, 5, false);
		action_lib_pc_type_scale(appScope, 6, false);
		verify(3, 6, "second emitter scale edits failed");
		std::fprintf(stderr, "native two particle types authored independently before history verified\n");
		std::fflush(stderr);
		global::ptype_edit = a;
		action_toolbar_undo(appScope);
		verify(3, 4, "undo merged separate particle types");
		if (global::ptype_edit != b)
			throw QString("native particle type history: undo restored wrong selection");
		action_toolbar_undo(appScope);
		verify(1, 4, "first emitter undo failed");
		if (global::ptype_edit != a)
			throw QString("native particle type history: first undo restored wrong selection");
		action_toolbar_redo(appScope);
		verify(3, 4, "first emitter redo failed");
		action_toolbar_redo(appScope);
		verify(3, 6, "second emitter redo failed");
		if (global::ptype_edit != b)
			throw QString("native particle type history: second redo restored wrong selection");
		std::fprintf(stderr, "native particle type history coalesces same emitter edits but preserves independent emitter undo redo\n");
		std::fflush(stderr);
	}

	static void CheckNativeResourceFormatHistory(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native resource format fixture directory failed");
		global::_app->project_folder = StringType(directory.path());
		global::_app->project_name = StringType("resource-format");
		global::_app->project_file = StringType(directory.filePath("resource-format.miproject"));
		const QString aPath = directory.filePath("format-a.png");
		const QString bPath = directory.filePath("format-b.png");
		QImage aImage(4, 4, QImage::Format_RGBA8888);
		QImage bImage(4, 4, QImage::Format_RGBA8888);
		aImage.fill(QColor(12, 34, 56, 255));
		bImage.fill(QColor(78, 90, 123, 255));
		if (!aImage.save(aPath) || !bImage.save(bPath))
			throw QString("native resource format fixture image creation failed");
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("native resource format fixture file read failed");
			return file.readAll();
		};
		const QByteArray aBytes = read(aPath), bBytes = read(bPath);
		const IntType a = new_res(appScope, StringType(aPath), e_res_type_TEXTURE);
		const IntType b = new_res(appScope, StringType(bPath), e_res_type_TEXTURE);
		auto* first = ObjTypeOpt(obj_resource, a);
		auto* second = ObjTypeOpt(obj_resource, b);
		if (!first || !second || a == b || save_id_find(first->save_id) != a || save_id_find(second->save_id) != b)
			throw QString("native resource format fixture import failed");
		res_load(ScopeAny(a));
		res_load(ScopeAny(b));
		const VarType aTexture = first->texture, bTexture = second->texture;
		if (aTexture == null_ || bTexture == null_ || aTexture == bTexture)
			throw QString("native resource format fixture texture load failed");
		first->material_format = e_material_FORMAT_LABPBR;
		second->material_format = e_material_FORMAT_SEUS;
		auto verify = [&](IntType expectedA, IntType expectedB, const char* phase) {
			if (first->material_format != expectedA || second->material_format != expectedB ||
				first->texture != aTexture || second->texture != bTexture ||
				ObjTypeOpt(obj_resource, a) != first || ObjTypeOpt(obj_resource, b) != second ||
				read(aPath) != aBytes || read(bPath) != bBytes)
				throw QString("native resource format history: %1").arg(phase);
		};
		global::res_edit = a;
		action_res_material_format(appScope, e_material_FORMAT_SEUS);
		action_res_material_format(appScope, e_material_FORMAT_LABPBR);
		action_res_material_format(appScope, e_material_FORMAT_SEUS);
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_SEUS, "first texture format edits failed");
		global::res_edit = b;
		action_res_material_format(appScope, e_material_FORMAT_LABPBR);
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_LABPBR, "second texture format edit failed");
		std::fprintf(stderr, "native texture resources and independent material formats authored before history verified\n");
		std::fflush(stderr);
		global::res_edit = a;
		action_toolbar_undo(appScope);
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_SEUS, "undo merged separate texture resources");
		if (global::res_edit != b)
			throw QString("native resource format history: undo restored wrong resource selection");
		action_toolbar_undo(appScope);
		verify(e_material_FORMAT_LABPBR, e_material_FORMAT_SEUS, "first texture undo failed");
		action_toolbar_redo(appScope);
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_SEUS, "first texture redo failed");
		action_toolbar_redo(appScope);
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_LABPBR, "second texture redo failed");
		if (global::res_edit != b)
			throw QString("native resource format history: redo restored wrong resource selection");
		if (!project_save(appScope))
			throw QString("native resource format fixture project save failed");
		const auto document = QJsonDocument::fromJson(read(directory.filePath("resource-format.miproject")));
		QJsonObject aSaved, bSaved;
		for (const auto& entry : document.object().value("resources").toArray())
		{
			const auto row = entry.toObject();
			if (row.value("id").toString() == first->save_id.ToStr().QStr())
				aSaved = row;
			if (row.value("id").toString() == second->save_id.ToStr().QStr())
				bSaved = row;
		}
		if (aSaved.isEmpty() || bSaved.isEmpty() ||
			aSaved.value("material_format").toInt(-1) != e_material_FORMAT_SEUS ||
			bSaved.value("material_format").toInt(e_material_FORMAT_LABPBR) != e_material_FORMAT_LABPBR)
			throw QString("native resource format history: authored format persistence failed");
		verify(e_material_FORMAT_SEUS, e_material_FORMAT_LABPBR, "save changed resources or texture bytes");
		std::fprintf(stderr, "native resource material format history preserves independent textures and exact authored save\n");
		std::fflush(stderr);
	}

	static void CheckNativeImageImportReplay(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid() || !QDir(directory.path()).mkpath("source") || !QDir(directory.path()).mkpath("project"))
			throw QString("native image import fixture directory failed");
		const QString folder = directory.filePath("project");
		const QString source = directory.filePath("source/replay.png");
		const QString local = directory.filePath("project/replay.png");
		global::_app->project_folder = StringType(folder);
		global::_app->project_name = StringType("image-replay");
		global::_app->project_file = StringType(QDir(folder).filePath("image-replay.miproject"));
		QImage image(4, 4, QImage::Format_RGBA8888);
		image.fill(QColor(21, 52, 84, 255));
		if (!image.save(source))
			throw QString("native image import fixture source creation failed");
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("native image import fixture file read failed");
			return file.readAll();
		};
		const QByteArray bytes = read(source);
		const auto existing = Object::GetAll(ID_obj_resource);
		action_res_image_load(appScope, StringType(source), e_res_type_TEXTURE);
		obj_resource* resource = nullptr;
		for (IntType id : Object::GetAll(ID_obj_resource))
			if (!existing.contains(id))
			{
				if (resource)
					throw QString("native image import fixture unexpected extra resource");
				resource = ObjTypeOpt(obj_resource, id);
			}
		if (!resource || resource->copied || resource->filename.ToStr().QStr() != "replay.png" ||
			resource->texture == null_ || read(local) != bytes)
			throw QString("native image import fixture initial import failed");
		const VarType saveId = resource->save_id;
		const auto originalFiles = QDir(folder).entryList(QDir::Files, QDir::Name);
		auto verify = [&](bool present, const char* phase) {
			const IntType id = save_id_find(saveId);
			auto* res = ObjTypeOpt(obj_resource, id);
			if ((!present && id != null_) || (present && (!res || res->texture == null_ ||
				res->filename.ToStr().QStr() != "replay.png" || res->copied)) ||
				QDir(folder).entryList(QDir::Files, QDir::Name) != originalFiles ||
				read(local) != bytes || read(source) != bytes)
				throw QString("native image import history: %1").arg(phase);
		};
		verify(true, "initial");
		action_toolbar_undo(appScope);
		verify(false, "undo retained original imported file");
		std::fprintf(stderr, "native image import and undo retained one original project texture verified\n");
		std::fflush(stderr);
		action_toolbar_redo(appScope);
		verify(true, "redo duplicated or renamed retained project texture");
		action_toolbar_undo(appScope);
		verify(false, "second undo");
		action_toolbar_redo(appScope);
		verify(true, "second redo");
		std::fprintf(stderr, "native image import replay retains exact project filename, resource identity and original bytes\n");
		std::fflush(stderr);
	}

	static void CheckNativeSaveAsMedia(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid() || !QDir(directory.path()).mkpath("project") ||
			!QDir(directory.path()).mkpath("failed-copy") || !QDir(directory.path()).mkpath("copy"))
			throw QString("native Save As media fixture directory failed");
		const QString folder = directory.filePath("project");
		const QString original = directory.filePath("project/original.miproject");
		const QString texture = directory.filePath("project/texture.png");
		const QString moved = directory.filePath("texture.png");
		global::_app->project_folder = StringType(folder);
		global::_app->project_name = StringType("original");
		global::_app->project_file = StringType(original);
		global::load_folder = StringType(folder);
		global::save_folder = StringType(folder);
		QImage image(4, 4, QImage::Format_RGBA8888);
		image.fill(QColor(17, 42, 91, 255));
		if (!image.save(texture))
			throw QString("native Save As media fixture texture creation failed");
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("native Save As media fixture file read failed");
			return file.readAll();
		};
		const QByteArray textureBytes = read(texture);
		const IntType id = new_res(appScope, StringType(texture), e_res_type_TEXTURE);
		auto* resource = ObjTypeOpt(obj_resource, id);
		if (!resource)
			throw QString("native Save As media fixture resource creation failed");
		resource->loaded = true;
		res_load(ScopeAny(id));
		project_reset_loaded(appScope);
		project_update_counts();
		if (resource->texture == null_ || !project_save(appScope))
			throw QString("native Save As media fixture original project save failed");
		const VarType saveId = resource->save_id;
		const VarType textureId = resource->texture;
		const VarType author = global::_app->project_author, description = global::_app->project_description;
		const QByteArray projectBytes = read(original);
		const auto originalJson = QJsonDocument::fromJson(projectBytes).object();
		bool referenced = false;
		for (const auto& entry : originalJson.value("resources").toArray())
			if (entry.toObject().value("id").toString() == saveId.ToStr().QStr())
				referenced = true;
		if (!referenced || !QFile::rename(texture, moved) || QFileInfo::exists(texture) || read(moved) != textureBytes)
			throw QString("native Save As media fixture missing source setup failed");
		std::fprintf(stderr, "native Save As media original saved and externally moved texture verified\n");
		std::fflush(stderr);
		const QString failedCopy = directory.filePath("failed-copy");
		if (project_save_as_to(appScope, StringType(failedCopy), StringType("copy"), author, description, false))
			throw QString("native Save As media accepted a missing source texture");
		if (global::_app->project_file != StringType(original) || global::_app->project_folder != StringType(folder) ||
			global::_app->project_name != "original" || global::_app->project_author != author ||
			global::_app->project_description != description || global::load_folder != StringType(folder) ||
			global::save_folder != StringType(folder) || save_id_find(saveId) != id || resource->texture != textureId ||
			global::_app->project_changed || QFileInfo::exists(QDir(failedCopy).filePath("copy.miproject")) ||
			read(original) != projectBytes || read(moved) != textureBytes)
			throw QString("native Save As media failed copy changed original state");
		if (!QFile::rename(moved, texture))
			throw QString("native Save As media fixture restore failed");
		const QString blockedCopy = directory.filePath("blocked-copy");
		if (!QDir(directory.path()).mkpath("blocked-copy/texture.png") ||
			project_save_as_to(appScope, StringType(blockedCopy), StringType("copy"), author, description, false) ||
			!QFileInfo(QDir(blockedCopy).filePath("texture.png")).isDir() ||
			QFileInfo::exists(QDir(blockedCopy).filePath("copy.miproject")) ||
			global::_app->project_file != StringType(original) || global::_app->project_folder != StringType(folder) ||
			global::_app->project_name != "original" || global::load_folder != StringType(folder) ||
			global::save_folder != StringType(folder) || resource->texture != textureId || save_id_find(saveId) != id ||
			global::_app->project_changed || read(original) != projectBytes || read(texture) != textureBytes)
			throw QString("native Save As media blocked destination changed original state");
		const QString copy = directory.filePath("copy");
		if (!project_save_as_to(appScope, StringType(copy), StringType("copy"), author, description, false) ||
			global::_app->project_file != StringType(QDir(copy).filePath("copy.miproject")) ||
			read(QDir(copy).filePath("texture.png")) != textureBytes || read(texture) != textureBytes ||
			read(original) != projectBytes || resource->texture != textureId || save_id_find(saveId) != id)
			throw QString("native Save As media retry failed");
		const auto saved = QJsonDocument::fromJson(read(QDir(copy).filePath("copy.miproject"))).object();
		if (saved.value("resources") != originalJson.value("resources"))
			throw QString("native Save As media retry changed resource references");
		std::fprintf(stderr, "native Save As media rejects missing files and preserves original project before exact retry\n");
		std::fflush(stderr);
	}

	static void CheckNativeBlockRescale(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native block rescale fixture directory failed");
		const QString folder = directory.path();
		const QString project = directory.filePath("rescale.miproject");
		global::_app->project_folder = StringType(folder);
		global::_app->project_name = StringType("rescale");
		global::_app->project_file = StringType(project);
		global::load_folder = StringType(folder);
		global::save_folder = StringType(folder);
		const QStringList faces{"north", "south", "east", "west", "up", "down"};
		const QColor colors[]{QColor(205, 35, 55), QColor(42, 184, 77), QColor(58, 89, 211),
			QColor(232, 178, 39), QColor(181, 62, 191), QColor(36, 184, 205)};
		QJsonObject textures, faceMap;
		for (int i = 0; i < faces.size(); ++i)
		{
			const QString name = QString("rescale-face-%1").arg(i);
			QImage image(16, 16, QImage::Format_RGBA8888);
			image.fill(colors[i]);
			image.setPixelColor(3, 5, Qt::white);
			image.setPixelColor(11, 10, Qt::black);
			if (!image.save(directory.filePath(name + ".png")))
				throw QString("native block rescale fixture texture save failed");
			textures.insert(faces[i], name);
			faceMap.insert(faces[i], QJsonObject{{"texture", "#" + faces[i]}, {"uv", QJsonArray{0, 0, 16, 16}}});
		}
		const double k = 1.082392200292394;
		struct Case { const char* name; QJsonObject rotation; VecType angles, scale; };
		const Case cases[]{
			{"right-off", {{"x", 90}, {"rescale", false}}, {90, 0, 0}, {1, 1, 1}},
			{"legacy", {{"axis", "x"}, {"angle", 22.5}, {"rescale", true}}, {22.5, 0, 0}, {1, k, k}},
			{"legacy-modern", {{"x", 22.5}, {"rescale", true}}, {22.5, 0, 0}, {1, k, k}},
			{"right-on", {{"x", 90}, {"rescale", true}}, {90, 0, 0}, {1, 1, 1}},
			{"mixed", {{"x", 90}, {"y", 22.5}, {"rescale", true}}, {90, 0, 22.5}, {k, k, 1}},
			{"mixed-off", {{"x", 90}, {"y", 22.5}, {"rescale", false}}, {90, 0, 22.5}, {1, 1, 1}},
			{"past-right", {{"x", 112.5}, {"rescale", true}}, {112.5, 0, 0}, {1, k, k}},
			{"negative-right", {{"x", -90}, {"rescale", true}}, {-90, 0, 0}, {1, 1, 1}},
		};
		auto verifyGeometry = [&](const Case& c, IntType id, const QString& fn) {
			const VarType parsed = block_load_model_file(StringType(fn), id);
			auto* model = ObjTypeOpt(obj_block_load_model_file, parsed);
			if (!model || model->element_amount != 1)
				throw QString("native block rescale fixture model parse failed");
			auto* element = ObjTypeOpt(obj_block_load_element, model->element.Value(0));
			if (!element || !element->rotated)
				throw QString("native block rescale fixture rotation missing");
			const VecType origin(8, 6, 7);
			const VecType zero(0, 0, 0), one(1, 1, 1);
			MatrixType expected = matrix_create(-origin, zero, one);
			expected = matrix_multiply(expected, matrix_create(zero, zero, c.scale));
			expected = matrix_multiply(expected, matrix_create(zero, VecType(c.angles.x, 0, 0), one));
			expected = matrix_multiply(expected, matrix_create(zero, VecType(0, 0, c.angles.z), one));
			expected = matrix_multiply(expected, matrix_create(zero, VecType(0, c.angles.y, 0), one));
			expected = matrix_multiply(expected, matrix_create(origin, zero, one));
			bool valid = true;
			for (int i = 0; i < 8; ++i)
			{
				const VecType p(i & 1 ? 13 : 2, i & 2 ? 8 : 1, i & 4 ? 10 : 3);
				const VecType actual = point3D_mul_matrix(p, element->matrix);
				const VecType oracle = point3D_mul_matrix(p, expected);
				if (!std::isfinite(actual.x) || !std::isfinite(actual.y) || !std::isfinite(actual.z) ||
					std::abs(actual.x - oracle.x) >= 0.0001 || std::abs(actual.y - oracle.y) >= 0.0001 ||
					std::abs(actual.z - oracle.z) >= 0.0001)
					std::fprintf(stderr, "native block rescale %s corner %d actual %.9g %.9g %.9g expected %.9g %.9g %.9g\n",
						c.name, i, double(actual.x), double(actual.y), double(actual.z), double(oracle.x), double(oracle.y), double(oracle.z));
				valid = valid && std::isfinite(actual.x) && std::isfinite(actual.y) && std::isfinite(actual.z) &&
					std::abs(actual.x - oracle.x) < 0.0001 && std::abs(actual.y - oracle.y) < 0.0001 &&
					std::abs(actual.z - oracle.z) < 0.0001 && actual.GetLength() < 64;
			}
			instance_destroy(ScopeAny(model->id));
			if (!valid)
				throw QString("native block rescale geometry differs from bounded oracle: %1").arg(c.name);
		};
		auto verifyMesh = [&](obj_resource* resource) {
			if (!resource || resource->model_format != e_model_format_BLOCK || resource->model_block_map == null_)
				throw QString("native block rescale fixture mesh missing");
			const IntType map = resource->model_block_map;
			IntType indices = 0;
			for (VarType key = ds_map_find_first(map); !is_undefined(key); key = ds_map_find_next(map, key))
			{
				const auto* vbuf = FindVertexBuffer(DsMap(map).Value(key).ToInt());
				if (!vbuf || !vbuf->completed || vbuf->bounds.empty)
					throw QString("native block rescale fixture incomplete mesh");
				indices += vbuf->numIndices;
				for (IntType i = 0; i < vbuf->numVertices; ++i)
				{
					const auto& v = vbuf->vertexData.Value(i);
					const VecType normal((v.data1 & 255) / 127.0 - 1,
						((v.data1 >> 8) & 255) / 127.0 - 1, ((v.data1 >> 16) & 255) / 127.0 - 1);
					if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
						std::abs(v.x) > 64 || std::abs(v.y) > 64 || std::abs(v.z) > 64 ||
						std::abs(normal.GetLength() - 1) > 0.03)
						throw QString("native block rescale fixture unbounded mesh or invalid normal");
				}
			}
			if (indices != 36)
				throw QString("native block rescale fixture expected all six complete faces");
		};
		auto previewPng = [&](IntType id, const QString& fn) {
			auto* preview = ObjTypeOpt(obj_preview, global::_app->res_preview);
			if (!preview)
				throw QString("native block rescale fixture preview missing");
			const VarType oldSurface = preview->surface, oldSelect = preview->select;
			preview->surface = surface_require(null_, 128, 128);
			preview->select = id;
			preview_reset_view(ScopeAny(preview->id));
			preview_surface_update(ScopeAny(preview->id), 0, 0, 128, 128, true, false, false);
			const IntType surf = preview->surface;
			const bool saved = surface_save(surf, StringType(fn));
			preview->surface = oldSurface;
			preview->select = oldSelect;
			surface_free(surf);
			QImage image(fn);
			if (!saved || image.size() != QSize(128, 128))
				throw QString("native block rescale fixture preview PNG missing");
			int opaque = 0;
			for (int y = 0; y < image.height(); ++y)
				for (int x = 0; x < image.width(); ++x)
					if (image.pixelColor(x, y).alpha() > 0)
						++opaque;
			if (opaque < 100 || opaque > 16000)
				throw QString("native block rescale fixture preview did not show bounded model");
			return image.convertToFormat(QImage::Format_RGBA8888);
		};
		QVector<VarType> ids;
		QVector<QImage> previews;
		for (const Case& c : cases)
		{
			QJsonObject rotation = c.rotation;
			rotation.insert("origin", QJsonArray{8, 7, 6});
			const QString fn = directory.filePath(QString(c.name) + ".json");
			QFile file(fn);
			const QJsonObject element{{"from", QJsonArray{2, 3, 1}}, {"to", QJsonArray{13, 10, 8}},
				{"rotation", rotation}, {"faces", faceMap}};
			const QByteArray json = QJsonDocument(QJsonObject{{"textures", textures},
				{"elements", QJsonArray{element}}}).toJson(QJsonDocument::Compact);
			if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size())
				throw QString("native block rescale fixture model save failed");
			file.close();
			const IntType id = new_res(appScope, StringType(fn), e_res_type_MODEL);
			auto* resource = ObjTypeOpt(obj_resource, id);
			if (!resource)
				throw QString("native block rescale fixture resource creation failed");
			verifyGeometry(c, id, fn);
			resource->loaded = true;
			res_load(ScopeAny(id));
			project_reset_loaded(appScope);
			project_update_counts();
			verifyMesh(resource);
			ids.append(resource->save_id);
			previews.append(previewPng(id, directory.filePath(QString(c.name) + ".png")));
			if (ids.size() == 3)
			{
				if (previews[1] != previews[2] || previews[0] == previews[1])
					throw QString("native block rescale fixture legacy and modern control PNG mismatch");
				std::fprintf(stderr, "native block rescale off and legacy controls verified with six-face native mesh and PNG\n");
				std::fflush(stderr);
			}
		}
		if (previews[0] != previews[3] || previews[4] == previews[5])
			throw QString("native block rescale fixture corrected PNG mismatch");
		if (!project_save(appScope) || !project_load(appScope, StringType(project), true))
			throw QString("native block rescale fixture project save and reopen failed");
		for (int i = 0; i < ids.size(); ++i)
		{
			const IntType id = save_id_find(ids[i]);
			auto* resource = ObjTypeOpt(obj_resource, id);
			verifyMesh(resource);
			if (previewPng(id, directory.filePath(QString("reopened-%1.png").arg(i))) != previews[i])
				throw QString("native block rescale fixture reopened PNG mismatch: %1").arg(cases[i].name);
		}
		std::fprintf(stderr, "native block rescale bounded geometry normals and exact control PNGs preserved after project reopen\n");
		std::fflush(stderr);
	}

	static void CheckNativeHistoryDirtySave(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native history dirty fixture directory failed");
		const QString file = directory.filePath("history-dirty.miproject");
		global::_app->project_folder = StringType(directory.path());
		global::_app->project_name = StringType("history-dirty");
		global::_app->project_file = StringType(file);
		const RealType original = global::_app->project_tempo.ToReal();
		const RealType edited = original == 32 ? 48 : 32;
		auto bytes = [&]() {
			QFile saved(file);
			if (!saved.open(QIODevice::ReadOnly))
				throw QString("native history dirty fixture file read failed");
			return saved.readAll();
		};
		auto save = [&](RealType expected) {
			if (!project_save(appScope) || global::_app->project_changed ||
				QJsonDocument::fromJson(bytes()).object().value("project").toObject().value("tempo").toDouble() != expected)
				throw QString("native history dirty fixture save failed");
			return bytes();
		};
		const QByteArray initial = save(original);
		action_toolbar_undo(appScope);
		action_toolbar_redo(appScope);
		if (global::_app->project_changed || global::_app->history_amount != 0 || bytes() != initial)
			throw QString("native history dirty fixture empty history changed project");
		action_project_tempo(appScope, edited, false);
		if (global::_app->project_tempo != edited || !global::_app->project_changed ||
			global::_app->history_amount != 1 || global::_app->history_pos != 0)
			throw QString("native history dirty fixture authored tempo failed");
		const QByteArray editedBytes = save(edited);
		if (editedBytes == initial)
			throw QString("native history dirty fixture edited save did not change bytes");
		std::fprintf(stderr, "native history dirty fixture authored tempo and saved clean state verified\n");
		std::fflush(stderr);
		action_toolbar_undo(appScope);
		if (global::_app->project_tempo != original || global::_app->history_pos != 1 || bytes() != editedBytes)
			throw QString("native history dirty fixture undo did not restore original tempo");
		if (!global::_app->project_changed)
			throw QString("native history dirty undo altered saved project without marking it changed");
		const QByteArray undoneBytes = save(original);
		action_toolbar_undo(appScope);
		if (global::_app->project_changed || global::_app->history_pos != 1 || bytes() != undoneBytes)
			throw QString("native history dirty fixture unavailable undo changed project");
		action_toolbar_redo(appScope);
		if (global::_app->project_tempo != edited || global::_app->history_pos != 0 || bytes() != undoneBytes)
			throw QString("native history dirty fixture redo did not restore edited tempo");
		if (!global::_app->project_changed)
			throw QString("native history dirty redo altered saved project without marking it changed");
		const QByteArray redoneBytes = save(edited);
		action_toolbar_redo(appScope);
		if (global::_app->project_changed || global::_app->history_pos != 0 || bytes() != redoneBytes)
			throw QString("native history dirty fixture unavailable redo changed project");
		if (!project_load(appScope, StringType(file), true) || global::_app->project_tempo != edited ||
			global::_app->project_changed || bytes() != redoneBytes)
			throw QString("native history dirty fixture reopened project differs");
		std::fprintf(stderr, "native undo and redo after save mark project changed, unavailable history remains clean, exact persisted tempo verified\n");
		std::fflush(stderr);
	}

	static void CheckNativeSubtreeVisibilityLock(ScopeAny appScope)
	{
		auto check = [&](bool locking) {
			project_reset(appScope);
			QTemporaryDir directory;
			if (!directory.isValid())
				throw QString("native subtree selection fixture directory failed");
			const QString file = directory.filePath("subtree.miproject");
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_name = StringType("subtree");
			global::_app->project_file = StringType(file);
			const QVector<IntType> ids{new_tl(e_tl_type_FOLDER), new_tl(e_tl_type_FOLDER),
				new_tl(e_tl_type_CAMERA), new_tl(e_tl_type_CAMERA)};
			for (IntType id : ids)
				if (!ObjTypeOpt(obj_timeline, id))
					throw QString("native subtree selection fixture timeline creation failed");
			tl_set_parent(ScopeAny(ids[1]), ids[0]);
			tl_set_parent(ScopeAny(ids[2]), ids[1]);
			QVector<VarType> saves;
			for (IntType id : ids)
			{
				auto* tl = ObjTypeOpt(obj_timeline, id);
				tl->hide = false;
				tl->lock = false;
				saves.append(tl->save_id);
			}
			tl_update_list(appScope);
			tl_update_length();
			tl_update_matrix(appScope);
			auto state = [&]() {
				QVector<bool> result;
				for (int i = 0; i < saves.size(); ++i)
				{
					auto* tl = ObjTypeOpt(obj_timeline, save_id_find(saves[i]));
					if (!tl || (i == 1 && tl->parent != save_id_find(saves[0])) ||
						(i == 2 && tl->parent != save_id_find(saves[1])) ||
						(locking ? bool(tl->hide) : bool(tl->lock)))
						throw QString("native subtree selection fixture identity, parent or independent state changed");
					result.append(locking ? bool(tl->lock) : bool(tl->hide));
				}
				return result;
			};
			const QVector<bool> clear{false, false, false, false};
			const QVector<bool> changed{true, true, true, false};
			auto select = [&](bool group) {
				tl_deselect_all();
				if (group)
				{
					tl_select(ScopeAny(ids[0]));
					tl_select(ScopeAny(ids[1]));
				}
				else
					tl_select(ScopeAny(ids[3]));
				app_update_tl_edit(appScope);
			};
			select(true);
			if (!ObjTypeOpt(obj_timeline, ids[0])->selected ||
				!ObjTypeOpt(obj_timeline, ids[1])->selected ||
				!ObjTypeOpt(obj_timeline, ids[1])->parent_is_selected ||
				state() != clear)
				throw QString("native subtree selection fixture overlapping selection missing");
			if (locking)
				action_tl_lock_select(appScope, true);
			else
				action_tl_hide_select(appScope, true);
			if (state() != changed)
				throw QString("native subtree selection fixture initial operation failed");
			select(false);
			action_toolbar_undo(appScope);
			const auto restored = state();
			if (restored != clear)
				throw QString("native subtree selection fixture unexpected undo state");
			if (!ObjTypeOpt(obj_timeline, ids[3])->selected)
				throw QString("native subtree selection fixture unrelated selection lost");
			action_toolbar_redo(appScope);
			if (state() != changed || !ObjTypeOpt(obj_timeline, ids[3])->selected)
				throw QString("native subtree selection fixture redo changed wrong target");
			if (!project_save(appScope) || !project_load(appScope, StringType(file), true) || state() != changed)
				throw QString("native subtree selection fixture persistence failed");
			project_reset(appScope);
		};
		check(false);
		check(true);
		std::fprintf(stderr, "native subtree hide and lock preserve overlapping selection undo redo and exact persisted targets\n");
		std::fflush(stderr);
	}

	static void CheckNativePlanarMirrorHistory(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native mirror fixture directory failed");
		const QString file = directory.filePath("mirror.miproject");
		global::_app->project_folder = StringType(directory.path());
		global::_app->project_name = StringType("mirror");
		global::_app->project_file = StringType(file);
		auto create = [&]() {
			const auto before = Object::GetAll(ID_obj_timeline);
			auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
			if (!bench)
				throw QString("native mirror fixture bench missing");
			const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
			bench->shape_type = e_shape_type_SURFACE;
			global::_app->bench_tab = e_bench_tab_SHAPE;
			global::_app->setting_place_new = false;
			action_bench_create(appScope, e_bench_button_CREATE);
			global::_app->bench_tab = oldTab;
			global::_app->setting_place_new = oldPlace;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
				{
					auto* tl = ObjTypeOpt(obj_timeline, id);
					if (tl && tl->type == e_tl_type_SURFACE)
						return id;
				}
			throw QString("native mirror fixture surface missing");
		};
		const QVector<IntType> ids{create(), create(), create()};
		QVector<VarType> saves;
		for (IntType id : ids)
			saves.append(ObjTypeOpt(obj_timeline, id)->save_id);
		auto select = [&](const QVector<int>& selected) {
			tl_deselect_all();
			for (int i : selected)
				tl_select(ScopeAny(ids[i]));
			app_update_tl_edit(appScope);
		};
		select({0, 1});
		action_tl_planar_mirror(appScope, true);
		if (!project_save(appScope) || global::_app->project_changed)
			throw QString("native mirror fixture clean save failed");
		const RealType history = global::_app->history_amount;
		using State = QVector<VarType>;
		auto state = [&]() {
			State out;
			for (int i = 0; i < saves.size(); ++i)
			{
				auto* tl = ObjTypeOpt(obj_timeline, save_id_find(saves[i]));
				if (!tl || tl->type != e_tl_type_SURFACE || bool(tl->planar_mirror) != (i < 2))
					throw QString("native mirror fixture timeline or enabled state changed");
				out << tl->planar_mirror_mix << tl->planar_mirror_roughness << tl->planar_mirror_tint;
			}
			return out;
		};
		const State initial = state();
		action_tl_planar_mirror_mix(appScope, 25, false);
		action_tl_planar_mirror_mix(appScope, 40, false);
		const State mix = state();
		action_tl_planar_mirror_roughness(appScope, 35, false);
		const State rough = state();
		const IntType tint = make_color_rgb(31, 95, 183);
		action_tl_planar_mirror_tint(appScope, tint);
		const State changed = state();
		if (mix[0] != 0.4 || mix[3] != 0.4 || rough[1] != 0.35 || rough[4] != 0.35 ||
			changed[2] != tint || changed[5] != tint ||
			changed[6] != initial[6] || changed[7] != initial[7] || changed[8] != initial[8])
			throw QString("native mirror fixture authored controls failed");
		std::fprintf(stderr, "native mirror mix roughness tint authored on two surfaces with unrelated control verified\n");
		std::fflush(stderr);
		if (!global::_app->project_changed || global::_app->history_amount != history + 3)
			throw QString("native planar mirror controls changed saved project without dirty state or history");
		select({2});
		for (const State& expected : {rough, mix, initial})
		{
			action_toolbar_undo(appScope);
			if (state() != expected || !ObjTypeOpt(obj_timeline, ids[2])->selected)
				throw QString("native mirror fixture independent control undo failed");
		}
		for (const State& expected : {mix, rough, changed})
		{
			action_toolbar_redo(appScope);
			if (state() != expected || !ObjTypeOpt(obj_timeline, ids[2])->selected)
				throw QString("native mirror fixture independent control redo failed");
		}
		if (!project_save(appScope))
			throw QString("native mirror fixture final save failed");
		select({0, 1});
		const RealType cleanHistory = global::_app->history_amount;
		action_tl_planar_mirror_mix(appScope, 40, false);
		if (global::_app->project_changed || global::_app->history_amount != cleanHistory || state() != changed)
			throw QString("native mirror fixture no-op changed clean project");
		if (!project_load(appScope, StringType(file), true) || state() != changed)
			throw QString("native mirror fixture persisted controls differ");
		std::fprintf(stderr, "native planar mirror mix roughness tint record grouped history and exact persisted controls\n");
		std::fflush(stderr);
	}

	static void CheckNativeRejectedAssetHistory(ScopeAny appScope)
	{
		QTemporaryDir directory;
		if (!directory.isValid())
			throw QString("native rejected asset fixture directory failed");
		const QString file = directory.filePath("asset-history.miproject");
		const QString rejected = directory.filePath("newer.miproject");
		const QString valid = directory.filePath("valid.miproject");
		global::_app->project_folder = StringType(directory.path());
		global::_app->project_name = StringType("asset-history");
		global::_app->project_file = StringType(file);
		const IntType camera = new_tl(e_tl_type_CAMERA);
		auto* timeline = ObjTypeOpt(obj_timeline, camera);
		if (!timeline)
			throw QString("native rejected asset fixture camera failed");
		timeline->name = StringType("asset import camera");
		tl_update_list(appScope);
		tl_update_length();
		tl_update_matrix(appScope);
		const VarType cameraId = timeline->save_id;
		const RealType originalTempo = global::_app->project_tempo.ToReal();
		const RealType editedTempo = originalTempo == 32 ? 48 : 32;
		action_project_tempo(appScope, editedTempo, false);
		action_toolbar_undo(appScope);
		if (global::_app->project_tempo != originalTempo || global::_app->history_pos != 1 ||
			!project_save(appScope) || global::_app->project_changed)
			throw QString("native rejected asset fixture clean saved redo missing");
		auto bytes = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("native rejected asset fixture read failed");
			return file.readAll();
		};
		auto write = [](const QString& path, const QByteArray& data) {
			QFile file(path);
			if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
				throw QString("native rejected asset fixture write failed");
		};
		const QByteArray initial = bytes(file);
		const QJsonObject document = QJsonDocument::fromJson(initial).object();
		if (!document.value("format").isDouble())
			throw QString("native rejected asset fixture native format missing");
		QJsonObject newer = document;
		newer["format"] = document["format"].toInt() + 100;
		write(rejected, QJsonDocument(newer).toJson(QJsonDocument::Compact));
		write(valid, initial);
		const VarType oldFormat = global::load_format;
		const RealType amount = global::_app->history_amount;
		const VarType redo = global::_app->history.Value(0);
		const auto timelines = Object::GetAll(ID_obj_timeline);
		const auto templates = Object::GetAll(ID_obj_template);
		const auto resources = Object::GetAll(ID_obj_resource);
		bool seen = false, expected = false;
		QTimer dismiss;
		QObject::connect(&dismiss, &QTimer::timeout, [&]() {
			if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
			{
				seen = true;
				expected = box->text() == text_get({ StringType("error/open_project_newer") }).ToStr().QStr();
				box->accept();
			}
		});
		dismiss.start(20);
		const bool loaded = asset_load(appScope, StringType(rejected));
		dismiss.stop();
		if (loaded || !seen || !expected || Object::GetAll(ID_obj_timeline) != timelines ||
			Object::GetAll(ID_obj_template) != templates || Object::GetAll(ID_obj_resource) != resources ||
			global::_app->project_file != StringType(file) || global::_app->project_tempo != originalTempo ||
			save_id_find(cameraId) != camera || bytes(file) != initial)
			throw QString("native rejected asset fixture failed to reject newer file without object mutation");
		std::fprintf(stderr, "native newer project asset rejection dialog and unchanged live scene and file verified\n");
		std::fflush(stderr);
		if (global::_app->history_amount != amount || global::_app->history_pos != 1 ||
			global::_app->history.Value(0) != redo || global::_app->project_changed)
			throw QString("native rejected asset import discarded redo or dirtied project");
		if (global::load_format != oldFormat)
			throw QString("native rejected asset import changed previous load format");
		action_toolbar_redo(appScope);
		if (global::_app->project_tempo != editedTempo || !global::_app->project_changed)
			throw QString("native rejected asset fixture preserved redo failed");
		action_toolbar_undo(appScope);
		if (global::_app->project_tempo != originalTempo || !project_save(appScope))
			throw QString("native rejected asset fixture preserved undo failed");
		if (!asset_load(appScope, StringType(valid)) || !global::_app->project_changed)
			throw QString("native rejected asset fixture valid retry failed");
		int cameras = 0;
		for (IntType id : Object::GetAll(ID_obj_timeline))
		{
			auto* tl = ObjTypeOpt(obj_timeline, id);
			if (tl && tl->type == e_tl_type_CAMERA && tl->name == "asset import camera")
				++cameras;
		}
		if (cameras != 2 || save_id_find(cameraId) != camera || bytes(valid) != initial)
			throw QString("native rejected asset fixture valid retry changed original");
		std::fprintf(stderr, "native rejected asset import preserves clean project redo and load format before valid retry\n");
		std::fflush(stderr);
	}

	static void CheckNativeAnimationClipRangeUi(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(), "Native clip range fixture directory failed");
		const QString file=directory.filePath("clip-range.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("clip-range");
		global::_app->project_file=StringType(file);
		auto createCube=[&]() -> obj_timeline* {
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench, "Native clip range bench missing");
			const VarType oldTab=global::_app->bench_tab, oldPlace=global::_app->setting_place_new;
			bench->shape_type=e_shape_type_CUBE;
			global::_app->bench_tab=e_bench_tab_SHAPE;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_CUBE)
						return tl;
			throw QString("Native clip range cube missing");
		};
		auto* source=createCube();
		auto* other=createCube();
		check(source && other && source!=other, "Native clip range distinct cubes missing");
		const QString sourceSave=source->save_id.ToStr().QStr(), otherSave=other->save_id.ToStr().QStr();
		const std::array<IntType,9> channels{e_value_POS_X,e_value_POS_Y,e_value_POS_Z,
			e_value_ROT_X,e_value_ROT_Y,e_value_ROT_Z,e_value_SCA_X,e_value_SCA_Y,e_value_SCA_Z};
		auto poseFor=[](double frame) {
			return QJsonArray{2*frame,frame+1,-frame,0,frame,0,1,1,1};
		};
		auto keyAt=[&](obj_timeline* tl, double frame) -> obj_keyframe* {
			obj_keyframe* key=nullptr;
			if (const auto* keys=FindList(tl->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* candidate=ObjTypeOpt(obj_keyframe,item.value.ToInt());
						candidate && candidate->position.ToReal()==frame)
						key=candidate;
			if (!key)
				key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(tl->id),RealType(frame)));
			check(key && key->position.ToReal()==frame, "Native clip range key missing");
			const auto pose=poseFor(frame);
			for (int i=0; i<int(channels.size()); ++i)
				key->value[channels[i]]=RealType(pose[i].toDouble());
			key->value[e_value_TRANSITION]=StringType("linear");
			key->value[e_value_CHANNEL_CURVES]=StringType("");
			tl->animated=true;
			return key;
		};
		for (double frame : {0.0,7.0,15.0}) keyAt(source,frame);
		auto* startKey=keyAt(source,4);
		auto* endKey=keyAt(source,10);
		auto* fractionalKey=keyAt(source,30.5);
		auto* otherKey=keyAt(other,100);
		check(!sourceSave.isEmpty() && !otherSave.isEmpty() && startKey && endKey && fractionalKey && otherKey,
			"Native clip range authored fixture incomplete");
		tl_update_list(scope);
		tl_update_values(ScopeAny(source->id));
		tl_update_values(ScopeAny(other->id));
		tl_update_matrix(scope);
		project_update_counts();
		tl_deselect_all();
		tl_select(ScopeAny(source->id));
		app_update_tl_edit(scope);
		QueueAnimationLayerDialog();
		qApp->processEvents();
		QPointer<QDialog> dialog;
		for (auto* widget : QApplication::topLevelWidgets())
			if (widget->objectName()=="animationLayersDialog")
				dialog=qobject_cast<QDialog*>(widget);
		check(dialog && dialog->isVisible(), "Native animation clip dialog absent");
		auto* capture=dialog->findChild<QPushButton*>("capture");
		check(capture && capture->isEnabled(), "Native clip Capture control missing");
		auto* range=dialog->findChild<QPushButton*>("captureSelectedRange");
		auto* first=dialog->findChild<QLineEdit*>("captureStart");
		auto* last=dialog->findChild<QLineEdit*>("captureEnd");
		auto* name=dialog->findChild<QLineEdit*>("clipName");
		auto* status=dialog->findChild<QLabel*>("animationLayerStatus");
		check(range && range->isVisible() && range->isEnabled() && first && last && name && status,
			"Native selected clip capture range controls missing");
		auto document=[]() {
			const auto result=ExecuteAnimationLayerAction("list_animation_layers",{{"include_keys",true}});
			if (!result.ok()) throw result.error;
			return result.value;
		};
		const auto empty=document();
		check(empty["clips"].toArray().isEmpty() && empty["tracks"].toArray().isEmpty(), "Native clip fixture library not empty");
		auto keys=[&](bool persistentComparison=false) {
			QVector<VarType> result;
			for (const QString& save : {sourceSave,otherSave})
			{
				const auto* tl=ObjTypeOpt(obj_timeline,save_id_find(StringType(save)).ToInt());
				check(tl, "Native clip fixture cube lost");
				const auto* list=FindList(tl->keyframe_list);
				check(list, "Native clip fixture key list lost");
				result.append(tl->save_id);
				result.append(IntType(list->vec.size()));
				for (const auto& item : list->vec)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
					check(key, "Native clip fixture key lost");
					result.append(key->position);
					for (IntType v=0; v<e_value_amount; ++v)
					{
						if (persistentComparison && v==e_value_SEED)
						{
							check(tl->type==e_tl_type_CUBE && !(key->value.Value(e_value_CUSTOM_SEED)>0) &&
								!(tl->value_default.Value(e_value_CUSTOM_SEED)>0) &&
								key->value.Value(e_value_SEED)==tl->value_default.Value(e_value_SEED) &&
								tl->value_default.Value(e_value_SEED)==global::_app->value_default.Value(e_value_SEED),
								"Native clip fixture seed is not an implicit cube default");
							continue;
						}
						result.append(tl_value_get_save_id(v,key->value.Value(v)));
					}
				}
			}
			return result;
		};
		auto selection=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
					result << VarType(id) << VarType(tl->selected) << VarType(tl->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id))
					result << VarType(id) << VarType(key->selected);
			return result;
		};
		auto state=[&] {
			auto result=selection();
			result << VarType(global::_app->history_amount) << VarType(global::_app->history_pos) << VarType(global::_app->project_changed);
			return result;
		};
		first->setText("1");
		last->setText("2");
		auto reject=[&](const QString& error) {
			const auto before=state(), authored=keys();
			range->click();
			check(first->text()=="1" && last->text()=="2" && status->text().contains(error) &&
				state()==before && keys()==authored && document()==empty, "Rejected clip range mutated editor or fields");
		};
		reject("Select keyframes on this cube");
		tl_deselect_all();
		tl_keyframe_select(otherKey->id);
		app_update_tl_edit(scope);
		reject("Select keyframes on this cube");
		tl_keyframe_select(fractionalKey->id);
		app_update_tl_edit(scope);
		reject("nonnegative integer");
		tl_deselect_all();
		fractionalKey->position=IntType(30);
		tl_update_length();
		check(project_save(scope) && !global::_app->project_changed, "Native clip range initial clean save failed");
		auto readSavedProject=[&] {
			QFile current(file);
			check(current.open(QIODevice::ReadOnly), "Native clip range saved file unavailable");
			QJsonParseError error;
			const auto parsed=QJsonDocument::fromJson(current.readAll(),&error);
			check(error.error==QJsonParseError::NoError && parsed.isObject(), "Native clip range saved file invalid");
			return parsed.object();
		};
		auto savedBaseKeys=[&](const QJsonObject& project) {
			QJsonObject result;
			for (const auto& entry : project["timelines"].toArray())
			{
				const auto row=entry.toObject();
				const QString id=row["id"].toString();
				if (id==sourceSave || id==otherSave)
				{
					check(row["default_values"].isObject() && row["keyframes"].isObject(), "Native clip serialized base values missing");
					const auto defaults=row["default_values"].toObject(), frames=row["keyframes"].toObject();
					check(!defaults.contains("SEED") && !defaults.contains("CUSTOM_SEED"), "Native clip fixture seed was serialized");
					for (auto it=frames.constBegin(); it!=frames.constEnd(); ++it)
					{
						const auto key=it.value().toObject();
						check(it.value().isObject() && !key.contains("SEED") && !key.contains("CUSTOM_SEED"),
							"Native clip fixture key seed was serialized");
					}
					result[id]=QJsonObject{{"defaults",defaults},{"keyframes",frames}};
				}
			}
			check(result.size()==2, "Native clip range serialized cube keys missing");
			return result;
		};
		const auto initiallySerialized=savedBaseKeys(readSavedProject());
		tl_keyframe_select(endKey->id);
		tl_keyframe_select(otherKey->id);
		tl_keyframe_select(startKey->id);
		app_update_tl_edit(scope);
		const auto authored=keys(), persistentAuthored=keys(true), beforeSelection=selection(), before=state();
		const auto history=global::_app->history_amount;
		check(global::_app->history_pos==0 && !global::_app->project_changed && startKey->selected &&
			endKey->selected && otherKey->selected && source->keyframe_select_amount==2 && other->keyframe_select_amount==1,
			"Native clip source and unrelated selected keys missing");
		range->click();
		check(first->text()=="4" && last->text()=="10" && status->text().contains("all base keys") &&
			keys()==authored && state()==before && document()==empty, "Selected range was not an exact read-only span");
		name->setText("selected motion");
		capture->click();
		const auto captured=document();
		const QJsonArray clips=captured["clips"].toArray();
		check(clips.size()==1 && captured["tracks"].toArray().isEmpty(), "Native range capture did not create one clip");
		const auto clip=clips.first().toObject();
		const QString clipId=clip["id"].toString();
		const QJsonArray expectedKeys{
			QJsonObject{{"frame",0},{"pose",poseFor(4)}},
			QJsonObject{{"frame",3},{"pose",poseFor(7)}},
			QJsonObject{{"frame",6},{"pose",poseFor(10)}}
		};
		const QJsonObject expectedClip{{"id",clipId},{"name","selected motion"},
			{"tempo",global::_app->project_tempo.ToReal()},{"keys",expectedKeys}};
		check(!clipId.isEmpty() && clip==expectedClip && keys()==authored && selection()==beforeSelection &&
			global::_app->history_amount==history+1 && global::_app->history_pos==0 && global::_app->project_changed,
			"Native selected range capture lost normalized endpoints or intervening base key");
		action_toolbar_undo(scope);
		check(document()==empty && keys()==authored && global::_app->history_amount==history+1 &&
			global::_app->history_pos==1, "Native selected clip capture undo failed");
		action_toolbar_redo(scope);
		check(document()==captured && keys()==authored && global::_app->history_amount==history+1 &&
			global::_app->history_pos==0, "Native selected clip capture redo failed");
		check(project_save(scope) && !global::_app->project_changed, "Native selected clip capture save failed");
		QFile saved(file);
		check(saved.open(QIODevice::ReadOnly), "Native selected clip saved file missing");
		const auto persisted=QJsonDocument::fromJson(saved.readAll()).object();
		saved.close();
		check(persisted["animation_layers"].toObject()==captured, "Native selected clip serialized values differ");
		check(savedBaseKeys(persisted)==initiallySerialized, "Native selected clip altered serialized base keys");
		check(project_load(scope,StringType(file),true), "Native selected clip project load rejected");
		check(document()==captured && !global::_app->project_changed, "Native selected clip reopened catalog or dirty state differs");
		check(keys(true)==persistentAuthored, "Native selected clip reopened persistent base values differ");
		check(project_save(scope) && !global::_app->project_changed, "Native selected clip reopened resave failed");
		const auto reserialized=readSavedProject();
		check(reserialized["animation_layers"].toObject()==captured && savedBaseKeys(reserialized)==initiallySerialized,
			"Native selected clip canonical resave changed authored values");
		qApp->processEvents();
		check(!dialog || !dialog->isVisible(), "Native clip panel survived project reset");
		std::fprintf(stderr,"native selected clip range captures inclusive normalized keys, read-only fill, history and persistence passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeAnimationClipRangeUiTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_ANIMATION_CLIP_RANGE_UI_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native clip range startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeAnimationClipRangeUi(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native clip range failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native clip range failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void CheckNativePoseClampFeedback(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(), "Native pose clamp feedback fixture directory failed");
		const QString file=directory.filePath("pose-clamp-feedback.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("pose-clamp-feedback");
		global::_app->project_file=StringType(file);
		auto createRig=[&]() -> obj_timeline* {
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench, "Native pose clamp feedback bench missing");
			const VarType oldTab=global::_app->bench_tab, oldPlace=global::_app->setting_place_new, oldModel=bench->model_name;
			bench->model_name=StringType("human");
			global::_app->bench_tab=e_bench_tab_CHARACTER;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model_name=oldModel;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_CHARACTER)
						return tl;
			throw QString("Native pose clamp feedback rig missing");
		};
		auto* rig=createRig();
		const QString rigId=rig->save_id.ToStr().QStr();
		check(!rigId.isEmpty(),"Native pose clamp feedback rig ID missing");
		auto findRig=[&] {
			auto* tl=ObjTypeOpt(obj_timeline,save_id_find(StringType(rigId)).ToInt());
			check(tl && tl->type==e_tl_type_CHARACTER,"Native pose clamp feedback rig lost");
			return tl;
		};
		auto partNamed=[&](const QString& name) -> obj_timeline* {
			const auto* root=findRig();
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_MODEL_PART &&
					tl->part_of==root->id && tl->model_part_name.ToStr().QStr()==name)
					return tl;
			throw QString("Native pose clamp feedback part missing: %1").arg(name);
		};
		auto key=[&](obj_timeline* part,double frame) {
			auto* kf=NativeTimelineEdit::FindKeyframe(part,frame);
			check(kf && kf->position.ToReal()==frame,"Native pose clamp feedback key missing");
			return kf;
		};
		auto animate=[&](double frame) {
			global::_app->timeline_marker=RealType(frame);
			app_update_animate(scope,false,null_,true);
		};
		auto success=[&](const PoseActionResult& result) {
			check(result.error.isEmpty(),result.error);
			return result.value;
		};
		animate(0);
		const auto neutral=success(CaptureNativePose(rig))["pose"].toObject();
		const auto neutralParts=neutral["parts"].toObject();
		check(neutralParts.contains("left_arm") && neutralParts.contains("right_arm"),
			"Native pose clamp feedback arm inventory missing");
		QJsonObject neutralRotations;
		for (auto it=neutralParts.constBegin();it!=neutralParts.constEnd();++it)
			neutralRotations[it.key()]=it.value().toObject()["rotation"];
		for (const auto frame : {0,12})
		{
			const auto unchanged=success(ApplyNativePose(rig,neutral,frame));
			check(unchanged["requested_rotations"].toObject()==neutralRotations &&
				unchanged["applied_rotations"].toObject()==neutralRotations &&
				unchanged["clamped_parts"].isArray() && unchanged["clamped_parts"].toArray().isEmpty(),
				"Native exact pose application feedback differs");
		}
		auto* left=partNamed("left_arm");
		auto* right=partNamed("right_arm");
		tl_deselect_all();
		tl_select(ScopeAny(left->id));
		app_update_tl_edit(scope);
		check(action_tl_modifier_add(scope,e_modifier_LIMIT_ROT),"Native pose clamp rotation limit modifier creation failed");
		auto* modifier=ObjTypeOpt(obj_timeline,tl_modifier_find(left->id,e_modifier_LIMIT_ROT).ToInt());
		check(modifier && modifier->type==e_tl_type_MODIFIER && modifier->parent==left->id,
			"Native pose clamp rotation limit modifier missing");
		const QString modifierId=modifier->save_id.ToStr().QStr();
		check(!modifierId.isEmpty(),"Native pose clamp modifier ID missing");
		auto findModifier=[&] {
			auto* mod=ObjTypeOpt(obj_timeline,save_id_find(StringType(modifierId)).ToInt());
			check(mod && mod->type==e_tl_type_MODIFIER && mod->modifier_type==e_modifier_LIMIT_ROT &&
				mod->parent==partNamed("left_arm")->id,"Native pose clamp modifier lost");
			return mod;
		};
		for (const auto frame : {0,12,24})
		{
			const QList<QPair<IntType,VarType>> edits{
				qMakePair(IntType(e_value_LIMIT_ROT_MAX_ENABLED_X),VarType(true)),
				qMakePair(IntType(e_value_LIMIT_ROT_MAX_X),VarType(IntType(frame==24 ? 120 : 30)))};
			check(NativeTimelineEdit::ApplyTimelineEdits(modifier,RealType(frame),true,edits),
				"Native pose clamp limit key authoring failed");
		}
		auto limitsAuthored=[&] {
			auto* mod=findModifier();
			for (const auto frame : {0,12,24})
			{
				const auto* kf=key(mod,frame);
				if (!(kf->value.Value(e_value_LIMIT_ROT_MAX_ENABLED_X)>0) ||
					kf->value.Value(e_value_LIMIT_ROT_MAX_X).ToReal()!=(frame==24 ? 120 : 30))
					return false;
			}
			return true;
		};
		check(limitsAuthored(),"Native pose clamp modifier authored values differ");
		auto clamp=[&](obj_timeline* part) {
			return tl_value_clamp_constraint(ScopeAny(part->id),e_value_ROT_X,tl_value_clamp(e_value_ROT_X,IntType(90))).ToReal();
		};
		auto checkLimit=[&](double frame,double expected) {
			animate(frame);
			auto* arm=partNamed("left_arm");
			auto* mod=findModifier();
			const auto modValue=mod->value.Value(e_value_LIMIT_ROT_MAX_X).ToReal();
			const auto armValue=arm->value.Value(e_value_LIMIT_ROT_MAX_X).ToReal();
			std::fprintf(stderr,"native pose clamp limit marker=%.0f mod_enabled=%d mod_max=%.17g arm_enabled=%d arm_max=%.17g left_clamp=%.17g right_clamp=%.17g\n",
				frame,mod->value.Value(e_value_LIMIT_ROT_MAX_ENABLED_X)>0 ? 1 : 0,modValue,
				arm->value.Value(e_value_LIMIT_ROT_MAX_ENABLED_X)>0 ? 1 : 0,armValue,clamp(arm),clamp(partNamed("right_arm")));
			check(modValue==expected && armValue==expected &&
				mod->value.Value(e_value_LIMIT_ROT_MAX_ENABLED_X)>0 && arm->value.Value(e_value_LIMIT_ROT_MAX_ENABLED_X)>0 &&
				clamp(arm)==std::min(90.0,expected) && clamp(partNamed("right_arm"))==90,
				"Native pose clamp evaluated rotation limit differs");
		};
		checkLimit(24,120);
		checkLimit(0,30);
		checkLimit(12,30);
		auto requested=neutral;
		auto requestedParts=neutralParts;
		for (const QString& name : {QString("left_arm"),QString("right_arm")})
		{
			auto part=requestedParts[name].toObject();
			auto rotation=part["rotation"].toArray();
			rotation[0]=(name=="left_arm" ? 90 : 45);
			part["rotation"]=rotation;
			requestedParts[name]=part;
		}
		requested["parts"]=requestedParts;
		auto effective=requested;
		auto effectiveParts=requestedParts;
		auto leftPart=effectiveParts["left_arm"].toObject();
		auto leftRotation=leftPart["rotation"].toArray();
		leftRotation[0]=30;
		leftPart["rotation"]=leftRotation;
		effectiveParts["left_arm"]=leftPart;
		effective["parts"]=effectiveParts;
		check(effective!=requested && effective!=neutral,"Native pose clamp feedback fixture lacks distinction");
		auto authored=[&](double frame) {
			QJsonObject parts;
			for (auto it=neutralParts.constBegin();it!=neutralParts.constEnd();++it)
			{
				auto* kf=key(partNamed(it.key()),frame);
				parts[it.key()]=QJsonArray{kf->value.Value(e_value_ROT_X).ToReal(),
					kf->value.Value(e_value_ROT_Y).ToReal(),kf->value.Value(e_value_ROT_Z).ToReal()};
			}
			return parts;
		};
		auto rotations=[](const QJsonObject& pose) {
			QJsonObject result;
			const auto parts=pose["parts"].toObject();
			for (auto it=parts.constBegin();it!=parts.constEnd();++it)
				result[it.key()]=it.value().toObject()["rotation"];
			return result;
		};
		auto raw=[] {
			QVector<VarType> result;
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* kf=ObjTypeOpt(obj_keyframe,id))
				{
					result << VarType(id) << kf->position;
					for (IntType v=0;v<e_value_amount;++v)
						result << tl_value_get_save_id(v,kf->value.Value(v));
				}
			return result;
		};
		auto selection=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
					result << VarType(id) << VarType(tl->selected) << VarType(tl->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* kf=ObjTypeOpt(obj_keyframe,id))
					result << VarType(id) << VarType(kf->selected);
			return result;
		};
		const auto before=raw();
		check(authored(0)==rotations(neutral) && authored(12)==rotations(neutral),"Native pose clamp authored setup differs");
		check(project_save(scope) && !global::_app->project_changed,"Native pose clamp initial clean save failed");
		const auto history=global::_app->history_amount;
		const auto selected=selection();
		const auto grouped=ApplyNativePose(rig,requested,12,true);
		check(grouped.error.contains("outside native limits") && grouped.value.isEmpty() && raw()==before && selection()==selected &&
			global::_app->history_amount==history && global::_app->history_pos==0 && !global::_app->project_changed,
			"Native grouped pose must reject destination constraint without edit");
		animate(0);
		check(clamp(left)==30 && global::_app->timeline_marker==IntType(0),"Native pose clamp start marker not distinct");
		const auto result=success(ApplyNativePose(rig,requested,12));
		const auto completed=result["completed"].toArray();
		QSet<QString> names;
		for (const auto& item : completed) names.insert(item.toString());
		check(completed.size()==neutralParts.size() && names.size()==neutralParts.size() &&
			result["frame"].toDouble()==12 && !result["undo_grouped"].toBool() &&
			result["save_id"].toString()==rigId,"Native ungrouped pose completion shape differs");
		for (auto it=neutralParts.constBegin();it!=neutralParts.constEnd();++it)
			check(names.contains(it.key()),"Native ungrouped pose completion missing part");
		check(authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
			limitsAuthored() &&
			clamp(left)==30 && clamp(right)==90 && global::_app->timeline_marker==IntType(12),
			"Native ungrouped pose did not author destination-limited arm and independent arm exactly");
		check(result["requested_rotations"].toObject()==rotations(requested) &&
			result["applied_rotations"].toObject()==authored(12) &&
			result["applied_rotations"].toObject()==rotations(effective) &&
			result["clamped_parts"].toArray()==QJsonArray{QString("left_arm")},
			"Native ungrouped pose feedback does not report exact authored rotations or adjusted part");
		std::fprintf(stderr,"native pose clamp feedback completed=%d left requested=90 authored=30 right requested=45 authored=45\n",completed.size());
		const auto after=raw();
		const int delta=int(global::_app->history_amount-history);
		check(delta>0 && global::_app->history_pos==0 && global::_app->project_changed,
			"Native ungrouped pose did not create history");
		for (int i=0;i<delta;++i) action_toolbar_undo(scope);
		check(raw()==before && authored(12)==rotations(neutral) && global::_app->history_pos==delta,
			"Native pose clamp undo did not preserve original keys");
		for (int i=0;i<delta;++i) action_toolbar_redo(scope);
		check(raw()==after && authored(12)==rotations(effective) && global::_app->history_pos==0 &&
			global::_app->history_amount==history+delta,"Native pose clamp redo differs");
		animate(12);
		check(success(CaptureNativePose(rig))["pose"].toObject()==effective,"Native pose clamp actual preview differs");
		check(project_save(scope) && !global::_app->project_changed,"Native pose clamp saved project failed");
		auto serialized=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly),"Native pose clamp saved file missing");
			QJsonParseError error;
			const auto doc=QJsonDocument::fromJson(saved.readAll(),&error);
			check(error.error==QJsonParseError::NoError && doc.isObject(),"Native pose clamp invalid saved project");
			QJsonObject value;
			for (const auto& item : doc.object()["timelines"].toArray())
			{
				const auto row=item.toObject();
				value[row["id"].toString()]=QJsonObject{{"defaults",row["default_values"]},{"keyframes",row["keyframes"]}};
			}
			check(value.size()>=neutralParts.size()+1,"Native pose clamp serialized timelines missing");
			return value;
		};
		const auto saved=serialized();
		check(project_load(scope,StringType(file),true),"Native pose clamp reopen failed");
		check(limitsAuthored(),"Native pose clamp reopened modifier authored keys differ");
		checkLimit(24,120);
		checkLimit(0,30);
		check(authored(0)==rotations(neutral),"Native pose clamp reopened frame zero differs");
		checkLimit(12,30);
		check(authored(12)==rotations(effective) && success(CaptureNativePose(findRig()))["pose"].toObject()==effective &&
			!global::_app->project_changed,"Native pose clamp reopened authored destination or preview differs");
		check(project_save(scope) && serialized()==saved && !global::_app->project_changed,
			"Native pose clamp canonical resave differs");
		std::fprintf(stderr,"native pose clamp feedback reports exact authored destination rotations, grouped rejection, history and persistence\n");
		std::fflush(stderr);
		checkLimit(24,120);
		success(ApplyNativePose(findRig(),neutral,24));
		check(authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
			authored(24)==rotations(neutral) && limitsAuthored(),
			"Native grouped cross-frame fixture needs existing neutral frame24 and unchanged earlier poses");
		check(project_save(scope) && !global::_app->project_changed,"Native grouped cross-frame fixture save failed");
		auto readBytes=[&] {
			QFile fp(file);
			check(fp.open(QIODevice::ReadOnly),"Native grouped cross-frame fixture file missing");
			return fp.readAll();
		};
		auto runtime=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::_app->timeline_marker_previous};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
				{
					result << VarType(id) << tl->keyframe_prev << tl->keyframe_current << tl->keyframe_next
						<< VarType(tl->keyframe_progress) << tl->keyframe_progress_ease
						<< VarType(tl->keyframe_animate) << tl->keyframe_transition
						<< VarType(tl->keyframe_value_cache_valid) << VarType(tl->keyframe_value_cache_reuse)
						<< tl->keyframe_value_cache_current << tl->keyframe_value_cache_next
						<< VarType(tl->keyframe_value_cache_animate) << VarType(tl->keyframe_value_cache_start)
						<< VarType(tl->update_value_flags) << VarType(tl->update_matrix)
						<< VarType(tl->modifier_values_applied) << VarType(tl->keyframe_value_cache_channels.Size());
					for (IntType i=0;i<tl->keyframe_value_cache_channels.Size();++i)
						result << tl->keyframe_value_cache_channels.Value(i);
					for (IntType v=0;v<e_value_amount;++v)
						result << tl_value_get_save_id(v,tl->value.Value(v));
				}
			return result;
		};
		const QByteArray crossBytes=readBytes();
		checkLimit(24,120);
		const auto invalidRuntime=runtime();
		const auto invalidRaw=raw(), invalidSelection=selection();
		const int invalidHistory=global::_app->history_amount, invalidHistoryPos=global::_app->history_pos;
		const auto invalid=ApplyNativePose(findRig(),requested,12,true);
		const bool invalidState=raw()==invalidRaw && selection()==invalidSelection && runtime()==invalidRuntime &&
			global::_app->history_amount==invalidHistory && global::_app->history_pos==invalidHistoryPos &&
			!global::_app->project_changed && readBytes()==crossBytes &&
			authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
			authored(24)==rotations(neutral) && limitsAuthored();
		const bool invalidCorrect=invalid.error.contains("outside native limits") && invalid.value.isEmpty() && invalidState;
		std::fprintf(stderr,"native grouped cross-frame restrictive marker=24 destination=12 expected=reject actual_error=%s left_authored=%.17g state_exact=%d\n",
			qPrintable(invalid.error),authored(12)["left_arm"].toArray()[0].toDouble(),int(invalidState));
		std::fflush(stderr);
		check(readBytes()==crossBytes && project_load(scope,StringType(file),true),
			"Native grouped cross-frame restrictive case changed owned saved project");
		checkLimit(0,30);
		check(authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
			authored(24)==rotations(neutral) && limitsAuthored() && !global::_app->project_changed &&
			readBytes()==crossBytes,
			"Native grouped cross-frame clean reload differs");
		const auto validRaw=raw(), validSelection=selection();
		const int validHistory=global::_app->history_amount, validHistoryPos=global::_app->history_pos;
		const auto validRuntime=runtime();
		const auto previewBefore=success(CaptureNativePose(findRig()))["pose"].toObject();
		const auto noop=ApplyNativePose(findRig(),neutral,24,true);
		check(noop.error.isEmpty() && noop.value["undo_grouped"].toBool() &&
			noop.value["changed_parts"].toInt()==0 && raw()==validRaw && selection()==validSelection &&
			runtime()==validRuntime && global::_app->history_amount==validHistory &&
			global::_app->history_pos==validHistoryPos && !global::_app->project_changed && readBytes()==crossBytes,
			"Native grouped destination no-op changed evaluated or authored state");
		const auto valid=ApplyNativePose(findRig(),requested,24,true);
		const bool validAuthored=authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
			authored(24)==rotations(requested) && limitsAuthored();
		const bool validState=selection()==validSelection && global::_app->history_amount==validHistory+1 &&
			global::_app->history_pos==0 && global::_app->project_changed && readBytes()==crossBytes &&
			clamp(partNamed("left_arm"))==30 &&
			success(CaptureNativePose(findRig()))["pose"].toObject()==previewBefore;
		const bool validCorrect=valid.error.isEmpty() && valid.value["undo_grouped"].toBool() &&
			valid.value["changed_parts"].toInt()==2 && validAuthored && validState;
		std::fprintf(stderr,"native grouped cross-frame permissive marker=0 destination=24 expected=apply actual_error=%s left_authored=%.17g state_exact=%d history_delta=%d\n",
			qPrintable(valid.error),authored(24)["left_arm"].toArray()[0].toDouble(),int(validState),
			int(global::_app->history_amount)-validHistory);
		std::fflush(stderr);
		if (validCorrect)
		{
			const auto appliedRaw=raw();
			check(appliedRaw!=validRaw,"Native grouped cross-frame valid pose did not change keys");
			action_toolbar_undo(scope);
			check(raw()==validRaw && authored(24)==rotations(neutral) &&
				global::_app->history_amount==validHistory+1 && global::_app->history_pos==1,
				"Native grouped cross-frame one undo did not restore keys");
			action_toolbar_redo(scope);
			check(raw()==appliedRaw && authored(24)==rotations(requested) &&
				global::_app->history_amount==validHistory+1 && global::_app->history_pos==0,
				"Native grouped cross-frame one redo differs");
			checkLimit(24,120);
			check(success(CaptureNativePose(findRig()))["pose"].toObject()==requested &&
				project_save(scope) && !global::_app->project_changed,
				"Native grouped cross-frame valid preview/save differs");
			const auto validSaved=serialized();
			check(project_load(scope,StringType(file),true),"Native grouped cross-frame valid reopen failed");
			checkLimit(24,120);
			check(authored(0)==rotations(neutral) && authored(12)==rotations(effective) &&
				authored(24)==rotations(requested) && limitsAuthored() &&
				success(CaptureNativePose(findRig()))["pose"].toObject()==requested &&
				!global::_app->project_changed && project_save(scope) && serialized()==validSaved,
				"Native grouped cross-frame persisted pose, limits or preview differ");
		}
		else
		{
			check(valid.error.isEmpty() || (raw()==validRaw && selection()==validSelection &&
				global::_app->history_amount==validHistory && global::_app->history_pos==validHistoryPos &&
				!global::_app->project_changed && readBytes()==crossBytes),
				"Native grouped cross-frame unexpected rejection mutated project");
		}
		check(invalidCorrect && validCorrect,"Native grouped pose used current limits instead of destination limits");
		std::fprintf(stderr,"native grouped pose evaluates exact destination limits across markers, history and persistence passed\n");
		std::fflush(stderr);
	}

	static bool RunNativePoseClampFeedbackTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_POSE_CLAMP_FEEDBACK_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native pose clamp feedback startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativePoseClampFeedback(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native pose clamp feedback failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native pose clamp feedback failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}


	static void CheckNativePosePlayheadUi(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(), "Native pose playhead fixture directory failed");
		const QString file=directory.filePath("pose-playhead.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("pose-playhead");
		global::_app->project_file=StringType(file);
		auto createRig=[&]() -> obj_timeline* {
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench, "Native pose playhead bench missing");
			const VarType oldTab=global::_app->bench_tab, oldPlace=global::_app->setting_place_new, oldModel=bench->model_name;
			bench->model_name=StringType("human");
			global::_app->bench_tab=e_bench_tab_CHARACTER;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE,false);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			bench->model_name=oldModel;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_CHARACTER)
						return tl;
			throw QString("Native pose playhead rig missing");
		};
		auto* rig=createRig();
		auto* other=createRig();
		const QString rigId=rig->save_id.ToStr().QStr(), otherId=other->save_id.ToStr().QStr();
		check(rig!=other && !rigId.isEmpty() && !otherId.isEmpty(), "Native pose playhead rigs missing");
		auto animate=[&](double marker) {
			global::_app->timeline_marker=RealType(marker);
			app_update_animate(scope,false,null_,true);
		};
		auto success=[&](const PoseActionResult& result) {
			check(result.error.isEmpty(), result.error);
			return result.value;
		};
		animate(0);
		const auto neutral=success(CaptureNativePose(rig))["pose"].toObject();
		check(success(CaptureNativePose(other))["pose"].toObject()==neutral, "Native pose playhead rigs differ");
		auto recipe=neutral;
		auto parts=recipe["parts"].toObject();
		check(parts.contains("left_arm") && parts.contains("right_arm"), "Native pose playhead human parts missing");
		for (const QString& name : {QString("left_arm"),QString("right_arm")})
		{
			auto part=parts[name].toObject();
			part["rotation"]=QJsonArray{12,23,34};
			parts[name]=part;
		}
		recipe["parts"]=parts;
		success(ApplyNativePose(rig,recipe,0));
		success(ApplyNativePose(rig,neutral,12));
		success(ApplyNativePose(other,neutral,0));
		success(ApplyNativePose(other,neutral,12));
		animate(0);
		check(success(CaptureNativePose(rig))["pose"].toObject()==recipe, "Native pose playhead source pose missing");
		const auto entry=success(ExecutePoseLibraryAction({{"action","capture"},{"save_id",rigId},{"name","playhead pose"}}));
		const QString poseId=entry["id"].toString();
		check(!poseId.isEmpty() && entry["pose"].toObject()==recipe, "Native pose playhead catalog missing");
		auto catalog=[&] { return success(ExecutePoseLibraryAction({{"action","get"},{"pose_id",poseId}})); };
		tl_deselect_all();
		tl_select(ScopeAny(rig->id));
		app_update_tl_edit(scope);
		QueuePoseLibraryDialog();
		qApp->processEvents();
		QPointer<QDialog> dialog;
		for (auto* widget : QApplication::topLevelWidgets())
			if (widget->objectName()=="poseLibraryDialog")
				dialog=qobject_cast<QDialog*>(widget);
		check(dialog && dialog->isVisible(), "Native pose playhead dialog absent");
		auto* usePlayhead=dialog->findChild<QPushButton*>("poseUsePlayhead");
		auto* apply=dialog->findChild<QPushButton*>("apply");
		auto* frame=dialog->findChild<QLineEdit*>("frame");
		auto* name=dialog->findChild<QLineEdit*>("name");
		auto* grouped=dialog->findChild<QCheckBox*>("grouped");
		auto* poses=dialog->findChild<QListWidget*>("poses");
		auto* status=dialog->findChild<QLabel*>("poseLibraryStatus");
		check(usePlayhead && usePlayhead->isVisible() && usePlayhead->isEnabled() && apply && frame &&
			name && grouped && poses && status && frame->text()=="0" && poses->currentItem() &&
			poses->currentItem()->data(Qt::UserRole).toString()==poseId, "Native pose playhead controls missing or initial state wrong");
		auto findRig=[&](const QString& save) {
			auto* tl=ObjTypeOpt(obj_timeline,save_id_find(StringType(save)).ToInt());
			check(tl && tl->type==e_tl_type_CHARACTER, "Native pose playhead rig lost");
			return tl;
		};
		auto rotations=[&] {
			QJsonObject result;
			for (const QString& id : {rigId,otherId})
			{
				QJsonObject model;
				const auto* root=findRig(id);
				for (IntType n : Object::GetAll(ID_obj_timeline))
					if (const auto* tl=ObjTypeOpt(obj_timeline,n); tl && tl->type==e_tl_type_MODEL_PART && tl->part_of==root->id)
					{
						QJsonObject keys;
						const auto* list=FindList(tl->keyframe_list);
						check(list, "Native pose playhead key list lost");
						for (const auto& item : list->vec)
						{
							const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
							check(key, "Native pose playhead key missing");
							keys[QString::number(key->position.ToReal(),'g',17)]=QJsonArray{
								key->value.Value(e_value_ROT_X).ToReal(),key->value.Value(e_value_ROT_Y).ToReal(),key->value.Value(e_value_ROT_Z).ToReal()};
						}
						check(keys.size()==2 && keys.contains("0") && keys.contains("12"), "Native pose playhead keyframe inventory wrong");
						model[tl->model_part_name.ToStr().QStr()]=keys;
					}
				check(model.size()==parts.size(), "Native pose playhead rig inventory wrong");
				result[id]=model;
			}
			return result;
		};
		auto rawKeys=[] {
			QVector<VarType> result;
			for (IntType n : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,n))
				{
					result << VarType(n) << VarType(key->position);
					for (IntType v=0; v<e_value_amount; ++v)
						result << tl_value_get_save_id(v,key->value.Value(v));
				}
			return result;
		};
		auto state=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount,
				global::_app->history_amount,global::_app->history_pos,global::_app->project_changed};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
					result << VarType(id) << VarType(tl->selected) << VarType(tl->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id))
					result << VarType(id) << VarType(key->selected);
			return result;
		};
		const auto beforeRot=rotations();
		auto expected=beforeRot;
		auto model=expected[rigId].toObject();
		for (auto it=parts.constBegin(); it!=parts.constEnd(); ++it)
		{
			auto keys=model[it.key()].toObject();
			keys["12"]=it.value().toObject()["rotation"];
			model[it.key()]=keys;
		}
		expected[rigId]=model;
		check(expected!=beforeRot, "Native pose playhead fixture lacks authored difference");
		check(project_save(scope) && !global::_app->project_changed, "Native pose playhead initial save failed");
		tl_deselect_all();
		tl_select(ScopeAny(other->id));
		app_update_tl_edit(scope);
		frame->setText("3");
		name->setText("untouched draft");
		grouped->setChecked(true);
		auto readOnly=[&](double marker, const QString& wanted, const QString& message) {
			animate(marker);
			const auto before=state(), raw=rawKeys();
			usePlayhead->click();
			check(frame->text()==wanted && status->text().contains(message) && name->text()=="untouched draft" &&
				grouped->isChecked() && poses->currentItem()->data(Qt::UserRole).toString()==poseId &&
				state()==before && rawKeys()==raw && rotations()==beforeRot && catalog()==entry,
				"Native pose playhead fill changed editor state, draft, selection, catalog or keys");
		};
		readOnly(5.5,"3","nonnegative integer");
		readOnly(12,"12","set to playhead");
		readOnly(12,"12","set to playhead");
		const auto history=global::_app->history_amount;
		check(!global::_app->project_changed && global::_app->history_pos==0 && apply->isEnabled(), "Native pose playhead clean apply setup failed");
		apply->click();
		check(status->text().contains("One undo") && rotations()==expected && catalog()==entry &&
			global::_app->history_amount==history+1 && global::_app->history_pos==0 && global::_app->project_changed,
			"Native pose playhead grouped apply changed wrong rig, frame or history");
		action_toolbar_undo(scope);
		check(rotations()==beforeRot && catalog()==entry && global::_app->history_amount==history+1 &&
			global::_app->history_pos==1, "Native pose playhead undo failed");
		action_toolbar_redo(scope);
		check(rotations()==expected && catalog()==entry && global::_app->history_amount==history+1 &&
			global::_app->history_pos==0, "Native pose playhead redo failed");
		animate(12);
		check(success(CaptureNativePose(rig))["pose"].toObject()==recipe &&
			success(CaptureNativePose(other))["pose"].toObject()==neutral, "Native pose playhead applied preview differs");
		check(project_save(scope) && !global::_app->project_changed, "Native pose playhead save failed");
		auto authored=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly), "Native pose playhead saved file missing");
			QJsonParseError error;
			const auto document=QJsonDocument::fromJson(saved.readAll(),&error);
			check(error.error==QJsonParseError::NoError && document.isObject(), "Native pose playhead invalid persisted project");
			QJsonObject result;
			for (const auto& value : document.object()["timelines"].toArray())
			{
				const auto row=value.toObject();
				check(!row["id"].toString().isEmpty(), "Native pose playhead persisted timeline ID missing");
				result[row["id"].toString()]=QJsonObject{{"defaults",row["default_values"]},{"keyframes",row["keyframes"]}};
			}
			check(result.size()>=2+2*parts.size(), "Native pose playhead serialized keys incomplete");
			return result;
		};
		const auto persisted=authored();
		check(project_load(scope,StringType(file),true), "Native pose playhead reopen failed");
		animate(12);
		check(rotations()==expected && catalog()==entry && success(CaptureNativePose(findRig(rigId)))["pose"].toObject()==recipe &&
			success(CaptureNativePose(findRig(otherId)))["pose"].toObject()==neutral && !global::_app->project_changed,
			"Native pose playhead reopened keys, preview or pose differ");
		check(project_save(scope) && !global::_app->project_changed && authored()==persisted,
			"Native pose playhead canonical resave differs");
		qApp->processEvents();
		check(!dialog || !dialog->isVisible(), "Native pose playhead dialog survived reset");
		std::fprintf(stderr,"native pose playhead fills only valid integer destination and preserves pinned rig, grouped history and persistence passed\n");
		std::fflush(stderr);
	}

	static bool RunNativePosePlayheadUiTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_POSE_PLAYHEAD_UI_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native pose playhead startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativePosePlayheadUi(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native pose playhead failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native pose playhead failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	BoolType ApplyLightStrengthStop(obj_timeline* light, RealType factor);

	static void CheckNativeLightStrengthStops(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(), "Native light stop fixture directory failed");
		const QString file=directory.filePath("light-stops.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("light-stops");
		global::_app->project_file=StringType(file);
		auto create=[&](IntType type) {
			auto* light=ObjTypeOpt(obj_timeline,new_tl(type));
			check(light && light->animated, "Native light fixture missing");
			return light;
		};
		auto* point=create(e_tl_type_POINT_LIGHT);
		auto* spot=create(e_tl_type_SPOT_LIGHT);
		auto* area=create(e_tl_type_AREA_LIGHT);
		area->hide=true;
		const QString pointSave=point->save_id.ToStr().QStr(), spotSave=spot->save_id.ToStr().QStr(), areaSave=area->save_id.ToStr().QStr();
		check(!pointSave.isEmpty() && !spotSave.isEmpty() && !areaSave.isEmpty() &&
			pointSave!=spotSave && pointSave!=areaSave && spotSave!=areaSave, "Native light IDs invalid");
		auto keyAt=[&](obj_timeline* light, RealType frame, RealType strength) {
			auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(light->id),frame));
			check(key && key->position.ToReal()==frame, "Native light key missing");
			key->value[e_value_LIGHT_STRENGTH]=strength;
			key->value[e_value_LIGHT_VOLUME_STRENGTH]=RealType(.25);
			key->value[e_value_LIGHT_SPECULAR_STRENGTH]=RealType(.375);
			key->value[e_value_LIGHT_COLOR]=make_color_rgb(224,192,160);
			key->value[e_value_LIGHT_RANGE]=IntType(200);
			key->value[e_value_TRANSITION]=StringType("linear");
			return key;
		};
		auto* first=keyAt(point,0,.75);
		auto* later=keyAt(point,10,1.25);
		auto* neighbor=keyAt(spot,0,.625);
		auto* zero=keyAt(area,0,0);
		auto* limit=keyAt(area,10,60000000);
		tl_update_list(scope);
		for (auto* light : {point,spot,area})
			tl_update_values(ScopeAny(light->id));
		tl_update_matrix(scope);
		project_update_counts();
		auto select=[&](obj_keyframe* key) {
			tl_deselect_all();
			global::_app->timeline_marker=key->position;
			tl_keyframe_select(key->id);
			app_update_tl_edit(scope);
		};
		auto authored=[&](IntType overrideKey=null_, RealType strength=0) {
			QVector<VarType> result;
			for (const QString& save : {pointSave,spotSave,areaSave})
			{
				const auto* light=ObjTypeOpt(obj_timeline,save_id_find(StringType(save)).ToInt());
				check(light, "Native light lost");
				const auto* keys=FindList(light->keyframe_list);
				check(keys, "Native light key list lost");
				result << VarType(light->save_id) << VarType(light->type) << VarType(light->shadows)
					<< VarType(light->realistic_falloff) << VarType(light->hide) << VarType(light->lock)
					<< VarType(IntType(keys->vec.size()));
				for (const auto& item : keys->vec)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
					check(key, "Native light key lost");
					result.append(key->position);
					for (IntType v=0; v<e_value_amount; ++v)
						result.append(tl_value_get_save_id(v,key->id==overrideKey && v==e_value_LIGHT_STRENGTH ?
							VarType(strength) : key->value.Value(v)));
				}
			}
			return result;
		};
		auto selection=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* light=ObjTypeOpt(obj_timeline,id))
					result << VarType(id) << VarType(light->selected) << VarType(light->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id))
					result << VarType(id) << VarType(key->selected);
			return result;
		};
		auto state=[&] {
			auto result=selection();
			result << VarType(global::_app->history_amount) << VarType(global::_app->history_pos)
				<< VarType(global::_app->project_changed) << VarType(global::_app->timeline_record_keyframes);
			return result;
		};
		auto reject=[&](obj_timeline* light, RealType factor) {
			const auto before=state(), values=authored();
			check(!ApplyLightStrengthStop(light,factor) && state()==before && authored()==values,
				"Rejected native light stop mutated editor or authored values");
		};
		tl_deselect_all();
		reject(point,2.0);
		select(first);
		reject(point,3.0);
		tl_keyframe_select(later->id);
		app_update_tl_edit(scope);
		reject(point,2.0);
		select(first);
		tl_keyframe_select(neighbor->id);
		app_update_tl_edit(scope);
		reject(point,2.0);
		select(first);
		global::_app->timeline_marker=IntType(10);
		reject(point,2.0);
		select(first);
		point->lock=true;
		reject(point,2.0);
		point->lock=false;
		select(zero);
		reject(area,.5);
		reject(area,2.0);
		select(limit);
		reject(area,2.0);
		select(first);
		check(project_save(scope) && !global::_app->project_changed, "Native light stop initial save failed");
		auto savedKeys=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly), "Native light stop save unavailable");
			QJsonParseError error;
			const auto project=QJsonDocument::fromJson(saved.readAll(),&error);
			check(error.error==QJsonParseError::NoError && project.isObject(), "Native light stop save invalid");
			QJsonObject result;
			for (const auto& entry : project.object()["timelines"].toArray())
			{
				const auto row=entry.toObject();
				const QString id=row["id"].toString();
				if (id==pointSave || id==spotSave || id==areaSave)
				{
					check(row["default_values"].isObject() && row["keyframes"].isObject(), "Native light serialized keys missing");
					result[id]=QJsonObject{{"defaults",row["default_values"]},{"keyframes",row["keyframes"]},
						{"shadows",row["shadows"]},{"realistic_falloff",row["realistic_falloff"]},{"hide",row["hide"]},{"lock",row["lock"]}};
				}
			}
			check(result.size()==3, "Native light stop saved lights missing");
			return result;
		};
		const auto baselineSaved=savedKeys();
		const auto baseline=authored(), doubled=authored(first->id,1.5);
		const auto originalSelection=selection();
		const auto history=global::_app->history_amount;
		global::_app->timeline_record_keyframes=true;
		check(ApplyLightStrengthStop(point,2.0) && global::_app->timeline_record_keyframes &&
			authored()==doubled && selection()==originalSelection && global::_app->history_amount==history+1 &&
			global::_app->history_pos==0 && global::_app->project_changed, "Native light double or recording isolation failed");
		global::_app->timeline_record_keyframes=false;
		check(ApplyLightStrengthStop(point,.5) && authored()==baseline && selection()==originalSelection &&
			global::_app->history_amount==history+2 && global::_app->history_pos==0, "Native light half failed");
		action_toolbar_undo(scope);
		check(authored()==doubled && global::_app->history_pos==1, "Native light half undo failed");
		action_toolbar_undo(scope);
		check(authored()==baseline && global::_app->history_pos==2, "Native light double undo failed");
		action_toolbar_redo(scope);
		check(authored()==doubled && global::_app->history_pos==1, "Native light double redo failed");
		action_toolbar_redo(scope);
		check(authored()==baseline && global::_app->history_pos==0, "Native light half redo failed");
		select(neighbor);
		const auto halfSpot=authored(neighbor->id,.3125);
		check(ApplyLightStrengthStop(spot,.5) && authored()==halfSpot, "Native spot light stop failed");
		select(limit);
		const auto halfArea=authored(limit->id,30000000);
		check(ApplyLightStrengthStop(area,.5) && authored()==halfArea, "Native area light bounded half failed");
		action_toolbar_undo(scope);
		check(authored()==halfSpot, "Native area light undo altered neighboring keys");
		select(first);
		const auto finalAuthored=authored(first->id,1.5);
		check(ApplyLightStrengthStop(point,2.0) && authored()==finalAuthored, "Native light final double failed");
		check(project_save(scope) && !global::_app->project_changed, "Native light stop save failed");
		auto expected=baselineSaved;
		for (const auto& edit : {qMakePair(pointSave,1.5),qMakePair(spotSave,.3125)})
		{
			auto row=expected[edit.first].toObject();
			auto frames=row["keyframes"].toObject();
			auto key=frames["0"].toObject();
			check(key["LIGHT_STRENGTH"].isDouble(), "Native light strength omitted from fixture");
			key["LIGHT_STRENGTH"]=edit.second;
			frames["0"]=key;
			row["keyframes"]=frames;
			expected[edit.first]=row;
		}
		check(savedKeys()==expected, "Native light stop serialized unrelated values changed");
		check(project_load(scope,StringType(file),true) && !global::_app->project_changed, "Native light stop reopen failed");
		check(project_save(scope) && !global::_app->project_changed && savedKeys()==expected,
			"Native light stop canonical reopen changed authored values");
		std::fprintf(stderr,"native light intensity stops preserve selected key bounds, separate history and canonical persistence passed\n");
		std::fflush(stderr);
	}

	static void CheckNativeChannelDragAxis(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(),"Native curve drag fixture directory failed");
		const QString file=directory.filePath("channel-drag-axis.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("channel-drag-axis");
		global::_app->project_file=StringType(file);
		const IntType id=new_tl(e_tl_type_CAMERA);
		auto* tl=ObjTypeOpt(obj_timeline,id);
		check(tl && !ds_list_size(tl->keyframe_list),"Native curve drag camera missing");
		tl->animated=true;
		if (tl->parent!=global::_app->id) tl_set_parent(ScopeAny(id),global::_app->id);
		check(tl->parent==global::_app->id,"Native curve drag camera not root");
		const IntType firstId=tl_keyframe_add(ScopeAny(id),0);
		const IntType lastId=tl_keyframe_add(ScopeAny(id),20);
		auto* first=ObjTypeOpt(obj_keyframe,firstId);
		auto* last=ObjTypeOpt(obj_keyframe,lastId);
		check(first && last && first->position==0 && last->position==20,"Native curve drag keys missing");
		first->value[e_value_POS_X]=0;
		last->value[e_value_POS_X]=100;
		ChannelCurves::Set initial{};
		initial[0]=ChannelCurves::Bezier{.25,2,.7333333333333333,.4};
		initial[1]=ChannelCurves::Bezier{.2,.31,.8,.87};
		first->value[e_value_CHANNEL_CURVES]=StringType(ChannelCurves::Encode(initial));
		tl_update_list(scope);
		tl_update_length();
		project_update_counts();
		const QString saveId=tl->save_id.ToStr().QStr();
		auto read=[&](obj_keyframe* key) {
			ChannelCurves::Set curves{};
			check(key && ChannelCurves::Decode(key->value.Value(e_value_CHANNEL_CURVES).ToStr().QStr(),curves),
				"Native curve drag stored curve invalid");
			check(curves[0].has_value() && curves[1].has_value(),"Native curve drag authored channels missing");
			return curves;
		};
		auto encoded=[&](obj_keyframe* key) { return ChannelCurves::Encode(read(key)); };
		auto sample=[&](obj_timeline* target,double frame) {
			global::_app->timeline_marker=RealType(frame);
			app_update_animate(scope,false,null_,true);
			return target->world_pos.Value(X_).ToReal();
		};
		auto select=[&] {
			sample(tl,0);
			tl_deselect_all();
			tl_keyframe_select(firstId);
			app_update_tl_edit(scope);
			check(EditableChannelCurve(tl,first,0),"Native curve drag selected outgoing key not editable");
		};
		const QString original=ChannelCurves::Encode(initial);
		const double originalPose=sample(tl,10);
		check(std::isfinite(originalPose) && originalPose!=0 && originalPose!=100 &&
			std::abs(originalPose-100*EvaluateChannelBezier(*initial[0],.5))<1e-4,
			"Native curve drag original overshoot pose differs");
		select();
		check(project_save(scope) && !global::_app->project_changed,"Native curve drag initial save failed");
		const auto initialHistory=global::_app->history_amount, initialPosition=global::_app->history_pos;

		auto drag=[&](int handle, IntType dx, IntType dy, bool returnOrigin, bool cancel) {
			select();
			const QString before=encoded(first);
			const auto history=global::_app->history_amount, position=global::_app->history_pos;
			const bool dirty=global::_app->project_changed;
			const auto curve=*read(first)[0];
			const RealType gx=100,gy=100,gw=200,gh=100;
			const RealType hx=gx+gw*(handle==0 ? curve.inX : curve.outX);
			const RealType rawY=gy+gh*(1-(handle==0 ? curve.inY : curve.outY));
			const RealType hy=std::clamp(rawY,gy-22+6,gy+gh+22-6);
			const IntType sx=IntType(std::lround(hx)),sy=IntType(std::lround(hy));
			check(std::abs(sx-hx)<=.5 && std::abs(sy-hy)<=.5,"Native curve graph hit fixture outside handle");
			auto& state=ActiveChannelCurveDrag();
			check(state.handle<0 && global::_app->window_busy==STR(0),"Native curve drag already busy");
			state.timeline=id; state.keyframe=firstId; state.channel=0; state.handle=handle;
			state.original=first->value.Value(e_value_CHANNEL_CURVES);
			state.initial=state.draft=curve;
			state.x=gx; state.y=gy; state.w=gw; state.h=gh;
			state.startX=RealType(sx); state.startY=RealType(sy);
			state.offsetX=state.startX-hx; state.offsetY=state.startY-hy;
			global::_app->window_busy=ChannelCurveDragBusy();
			const IntType oldX=gmlGlobal::mouse_x,oldY=gmlGlobal::mouse_y;
			const BoolType oldLeft=global::_app->mouse_left;
			global::_app->mouse_left=true;
			gmlGlobal::mouse_x=sx+dx; gmlGlobal::mouse_y=sy+dy;
			UpdateChannelCurveDrag(true);
			check(state.handle==handle && encoded(first)==before && global::_app->history_amount==history &&
				global::_app->history_pos==position && bool(global::_app->project_changed)==dirty,
				"Native curve draft committed before release");
			const auto draft=state.draft;
			if (returnOrigin) { gmlGlobal::mouse_x=sx; gmlGlobal::mouse_y=sy; }
			global::_app->mouse_left=false;
			UpdateChannelCurveDrag(!cancel);
			gmlGlobal::mouse_x=oldX; gmlGlobal::mouse_y=oldY;
			global::_app->mouse_left=oldLeft;
			check(state.handle<0 && global::_app->window_busy==STR(0),"Native curve drag did not finish");
			if (returnOrigin || cancel || (dx==0 && dy==0))
				check(encoded(first)==before && global::_app->history_amount==history &&
					global::_app->history_pos==position && bool(global::_app->project_changed)==dirty,
					"Native curve no-op or cancelled drag changed authored state");
			else
			{
				check(SameChannelBezier(*read(first)[0],draft) && encoded(first)!=before &&
					global::_app->history_pos==0 && global::_app->history_amount==history-position+1 &&
					global::_app->project_changed,"Native curve release did not commit actual draft");
				check(SameChannelBezier(*read(first)[1],*initial[1]) &&
					first->value.Value(e_value_POS_X)==0 && last->value.Value(e_value_POS_X)==100,
					"Native curve drag changed unrelated authored values");
			}
			return draft;
		};
		drag(0,0,0,false,false);
		drag(1,20,-10,true,false);
		drag(1,20,-10,false,true);
		check(encoded(first)==original && global::_app->history_amount==initialHistory &&
			global::_app->history_pos==initialPosition && !global::_app->project_changed,
			"Native curve neutral controls changed history");
		auto both=drag(1,20,-10,false,false);
		check(both.inX==initial[0]->inX && both.inY==initial[0]->inY &&
			both.outX==.83 && both.outY==.5,"Native genuine two-axis drag differs");
		const QString diagonal=encoded(first);
		const double diagonalPose=sample(tl,10);
		check(diagonalPose!=originalPose && global::_app->history_amount==initialHistory+1,
			"Native two-axis drag did not change pose and history");
		action_toolbar_undo(scope);
		check(encoded(first)==original && sample(tl,10)==originalPose,"Native two-axis undo differs");
		drag(1,20,-10,true,false);
		drag(1,20,-10,false,true);
		action_toolbar_redo(scope);
		check(encoded(first)==diagonal && sample(tl,10)==diagonalPose,"Native two-axis redo differs");
		action_toolbar_undo(scope);
		check(encoded(first)==original,"Native two-axis final undo differs");

		const auto horizontal=drag(0,20,0,false,false);
		check(horizontal.inX==.35 && horizontal.outX==initial[0]->outX && horizontal.outY==initial[0]->outY,
			"Native horizontal drag did not change only selected handle timing");
		const QString horizontalActual=encoded(first);
		const double horizontalPose=sample(tl,10);
		check(horizontalPose!=originalPose && std::abs(horizontalPose-100*EvaluateChannelBezier(horizontal,.5))<1e-4,
			"Native horizontal authored curve did not affect actual pose");
		action_toolbar_undo(scope);
		check(encoded(first)==original && sample(tl,10)==originalPose,"Native horizontal undo differs");
		action_toolbar_redo(scope);
		check(encoded(first)==horizontalActual && sample(tl,10)==horizontalPose,"Native horizontal redo differs");

		const auto vertical=drag(1,0,-10,false,false);
		check(vertical.outY==.5 && vertical.inX==horizontal.inX && vertical.inY==horizontal.inY,
			"Native vertical drag did not change only selected handle magnitude");
		const QString verticalActual=encoded(first);
		const double verticalPose=sample(tl,10);
		check(verticalPose!=horizontalPose && std::abs(verticalPose-100*EvaluateChannelBezier(vertical,.5))<1e-4,
			"Native vertical authored curve did not affect actual pose");
		action_toolbar_undo(scope);
		check(encoded(first)==horizontalActual && sample(tl,10)==horizontalPose,"Native vertical undo differs");
		action_toolbar_redo(scope);
		check(encoded(first)==verticalActual && sample(tl,10)==verticalPose,"Native vertical redo differs");
		check(project_save(scope) && !global::_app->project_changed,"Native curve drag final save failed");
		check(project_load(scope,StringType(file),true),"Native curve drag reopen failed");
		auto* reopened=ObjTypeOpt(obj_timeline,save_id_find(StringType(saveId)).ToInt());
		check(reopened && ds_list_size(reopened->keyframe_list)==2,"Native curve drag reopened camera missing");
		auto* reopenedFirst=ObjTypeOpt(obj_keyframe,DsList(reopened->keyframe_list).Value(0).ToInt());
		check(encoded(reopenedFirst)==verticalActual && sample(reopened,10)==verticalPose &&
			!global::_app->project_changed,"Native curve drag reopen changed stored curve or pose");
		std::fprintf(stderr,"NATIVE_CHANNEL_DRAG_AXIS horizontal_y=%.17g vertical_x=%.17g original_pose=%.17g horizontal_pose=%.17g vertical_pose=%.17g\n",
			horizontal.inY,vertical.outX,originalPose,horizontalPose,verticalPose);
		std::fprintf(stderr,"native curve drag neutral, two-axis, history and persistence controls passed\n");
		check(horizontal.inY==initial[0]->inY && vertical.outX==initial[0]->outX,
			"Native orthogonal curve drag changed untouched authored axis");
		std::fprintf(stderr,"native curve drag preserves untouched authored handle axis\n");
		std::fflush(stderr);
	}

	static bool RunNativeChannelDragAxisTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_CHANNEL_DRAG_AXIS_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native curve drag startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state!="" ||
			global::mc_res==null_ || !World::preview) return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeChannelDragAxis(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native curve drag failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native curve drag failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeLayerFitEndUi(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(),"Native layer retiming fixture directory failed");
		const QString file=directory.filePath("layer-retiming.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("layer-retiming");
		global::_app->project_file=StringType(file);
		auto createCube=[&]() -> obj_timeline* {
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"Native layer retiming bench missing");
			const VarType oldTab=global::_app->bench_tab, oldPlace=global::_app->setting_place_new;
			bench->shape_type=e_shape_type_CUBE;
			global::_app->bench_tab=e_bench_tab_SHAPE;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_CUBE)
						return tl;
			throw QString("Native layer retiming cube missing");
		};
		auto* source=createCube();
		auto* target=createCube();
		check(source && target && source!=target,"Native independent layer retiming cubes missing");
		if (source->parent!=global::_app->id) tl_set_parent(ScopeAny(source->id),global::_app->id);
		if (target->parent!=global::_app->id) tl_set_parent(ScopeAny(target->id),global::_app->id);
		check(source->parent==global::_app->id && target->parent==global::_app->id,"Native layer retiming root cubes missing");
		const QString sourceSave=source->save_id.ToStr().QStr(),targetSave=target->save_id.ToStr().QStr();
		const std::array<IntType,9> channels{e_value_POS_X,e_value_POS_Y,e_value_POS_Z,
			e_value_ROT_X,e_value_ROT_Y,e_value_ROT_Z,e_value_SCA_X,e_value_SCA_Y,e_value_SCA_Z};
		auto keyAt=[&](obj_timeline* tl,double frame,double x) {
			obj_keyframe* key=nullptr;
			if (const auto* keys=FindList(tl->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* candidate=ObjTypeOpt(obj_keyframe,item.value.ToInt());
						candidate && candidate->position.ToReal()==frame)
						key=candidate;
			if (!key)
				key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(tl->id),RealType(frame)));
			check(key && key->position.ToReal()==frame,"Native layer retiming key missing");
			const std::array<double,9> pose{x,0,0,0,0,0,1,1,1};
			for (int i=0;i<int(channels.size());++i) key->value[channels[i]]=RealType(pose[i]);
			key->value[e_value_TRANSITION]=StringType("linear");
			key->value[e_value_CHANNEL_CURVES]=StringType("");
			tl->animated=true;
		};
		keyAt(source,0,10);
		keyAt(source,8,26);
		keyAt(target,0,100);
		tl_update_list(scope);
		tl_update_values(ScopeAny(source->id));
		tl_update_values(ScopeAny(target->id));
		tl_update_matrix(scope);
		project_update_counts();
		global::_app->project_tempo=IntType(24);
		auto action=[](const QString& name,const QJsonObject& args) {
			const auto result=ExecuteAnimationLayerAction(name,args);
			if (!result.ok()) throw result.error;
			return result.value;
		};
		const QString clip=action("create_animation_layer_clip",{{"save_id",sourceSave},
			{"name","retime clip"},{"start_frame",0},{"end_frame",8}})["clip_id"].toString();
		const QString stillClip=action("create_animation_layer_clip",{{"save_id",sourceSave},
			{"name","still clip"},{"start_frame",0},{"end_frame",0}})["clip_id"].toString();
		global::_app->project_tempo=IntType(48);
		tl_update_length();
		const QString movedId=action("set_animation_layer",{{"save_id",targetSave},{"clip_id",clip},
			{"start_frame",2},{"speed",1},{"weight",.5},{"mask",int(LayerPosition)},{"cycles",2},
			{"fade_in",1.0/3.0},{"fade_out",.2},{"fade_curve","linear"}})["layer_id"].toString();
		const QString controlId=action("set_animation_layer",{{"save_id",targetSave},{"clip_id",stillClip},
			{"start_frame",2.25},{"weight",.3},{"mask",int(LayerRotation)}})["layer_id"].toString();
		const QString unrelatedId=action("set_animation_layer",{{"save_id",sourceSave},{"clip_id",clip},
			{"start_frame",7.125},{"enabled",false}})["layer_id"].toString();
		check(!clip.isEmpty() && !stillClip.isEmpty() && !movedId.isEmpty() && !controlId.isEmpty() &&
			!unrelatedId.isEmpty(),"Native retiming catalog or tracks missing");
		auto document=[&] { return action("list_animation_layers",{{"include_keys",true}}); };
		auto sample=[&](obj_timeline* cube,double marker) {
			global::_app->timeline_marker=RealType(marker);
			app_update_animate(scope,false,null_,true);
			return cube->world_pos.Value(X_).ToReal();
		};
		check(sample(target,1)==100,"Native retiming base pose differs");
		const double oldFade=sample(target,12),oldSeam=sample(target,18),oldLate=sample(target,19);
		check(oldFade==62.5 && oldSeam==55 && oldLate<100 && oldLate!=oldSeam &&
			sample(target,34)==100,"Native original repeated fade or cycle timing differs");
		check(sample(target,7)!=oldFade,"Native original and fitted times accidentally coincide");
		tl_deselect_all();
		tl_select(ScopeAny(target->id));
		app_update_tl_edit(scope);
		QueueAnimationLayerDialog();
		qApp->processEvents();
		QPointer<QDialog> dialog;
		for (auto* widget : QApplication::topLevelWidgets())
			if (widget->objectName()=="animationLayersDialog") dialog=qobject_cast<QDialog*>(widget);
		check(dialog && dialog->isVisible(),"Native retiming panel missing");
		auto* layers=dialog->findChild<QListWidget*>("layers");
		auto* fit=dialog->findChild<QPushButton*>("layerFitEnd");
		auto* end=dialog->findChild<QLineEdit*>("layerEndFrame");
		auto* endLabel=dialog->findChild<QLabel*>("layerEndLabel");
		auto* status=dialog->findChild<QLabel*>("animationLayerStatus");
		auto* start=dialog->findChild<QLineEdit*>("start");
		auto* speed=dialog->findChild<QLineEdit*>("speed");
		auto* weight=dialog->findChild<QLineEdit*>("weight");
		auto* fadeIn=dialog->findChild<QLineEdit*>("fadeIn");
		auto* fadeOut=dialog->findChild<QLineEdit*>("fadeOut");
		auto* cycles=dialog->findChild<QSpinBox*>("cycles");
		auto* mute=dialog->findChild<QCheckBox*>("mute");
		auto* curve=dialog->findChild<QComboBox*>("fadeCurve");
		check(layers && layers->count()==2 && fit && end && endLabel && status && start && speed &&
			weight && fadeIn && fadeOut && cycles && mute && curve,"Native retiming controls missing");
		auto select=[&](const QString& id) {
			for (int i=0;i<layers->count();++i)
				if (layers->item(i)->data(Qt::UserRole).toString()==id)
				{
					layers->setCurrentRow(i);
					return;
				}
			throw QString("Native retiming layer row missing");
		};
		select(controlId);
		check(!fit->isEnabled() && !end->isEnabled() && end->text()=="2.25","Native zero-duration layer fit not disabled");
		select(movedId);
		check(fit->isVisible() && fit->isEnabled() && end->text()=="34" && endLabel->text().contains("34"),
			"Native retiming original end not evaluated using clip tempo and cycles");
		auto selection=[] {
			QVector<VarType> v{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
					v << VarType(id) << VarType(tl->selected) << VarType(tl->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id)) v << VarType(id) << VarType(key->selected);
			return v;
		};
		auto keys=[&] {
			QVector<VarType> v;
			for (const auto* tl : {source,target})
			{
				const auto* list=FindList(tl->keyframe_list);
				check(list,"Native retiming base key list missing");
				v << tl->save_id << VarType(IntType(list->vec.size()));
				for (const auto& item : list->vec)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
					check(key,"Native retiming base key missing");
					v << key->position;
					for (IntType n=0;n<e_value_amount;++n)
						v << tl_value_get_save_id(n,key->value.Value(n));
				}
			}
			return v;
		};
		tl_deselect_all();
		tl_select(ScopeAny(source->id));
		app_update_tl_edit(scope);
		const auto baseKeys=keys();
		check(project_save(scope) && !global::_app->project_changed,"Native retiming initial save failed");
		auto readSaved=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly),"Native retiming saved project unavailable");
			QJsonParseError error;
			const auto parsed=QJsonDocument::fromJson(saved.readAll(),&error);
			check(error.error==QJsonParseError::NoError && parsed.isObject(),"Native retiming saved project invalid");
			return parsed.object();
		};
		auto savedBase=[&] {
			QJsonObject base;
			for (const auto& entry : readSaved()["timelines"].toArray())
			{
				const auto tl=entry.toObject();
				const QString id=tl["id"].toString();
				if (id==sourceSave || id==targetSave)
					base[id]=QJsonObject{{"defaults",tl["default_values"]},{"keyframes",tl["keyframes"]}};
			}
			check(base.size()==2,"Native retiming serialized base cubes missing");
			return base;
		};
		const auto initialBase=savedBase(),initial=document();
		auto expected=initial;
		auto tracks=initial["tracks"].toArray();
		int changedRows=0;
		for (int t=0;t<tracks.size();++t)
		{
			auto track=tracks[t].toObject();
			if (track["target"].toString()!=targetSave) continue;
			auto entries=track["layers"].toArray();
			for (int i=0;i<entries.size();++i)
			{
				auto layer=entries[i].toObject();
				if (layer["id"].toString()!=movedId) continue;
				check(i==0 && layer["start"].toDouble()==2 && layer["speed"].toDouble()==1 &&
					layer["cycles"].toInt()==2 && layer["fade_in"].toDouble()==1.0/3.0,
					"Native retiming exact authored values missing");
				layer["speed"]=2;
				entries[i]=layer;
				++changedRows;
			}
			track["layers"]=entries;
			tracks[t]=track;
		}
		expected["tracks"]=tracks;
		check(changedRows==1,"Native retiming expected document invalid");
		const auto history=global::_app->history_amount;
		const auto beforeSelection=selection();
		start->setText("123");
		speed->setText("9");
		weight->setText("0.9");
		fadeIn->setText("99");
		fadeOut->setText("1");
		cycles->setValue(4);
		mute->setChecked(true);
		curve->setCurrentIndex(curve->findData(QString("smoothstep")));
		auto draftsPreserved=[&](const QString& wantedSpeed) {
			return start->text()=="123" && speed->text()==wantedSpeed && weight->text()=="0.9" &&
				fadeIn->text()=="99" && fadeOut->text()=="1" && cycles->value()==4 && mute->isChecked() &&
				curve->currentData().toString()=="smoothstep";
		};
		auto typeEnd=[&](const QString& value) {
			QString edited;
			const auto connection=QObject::connect(end,&QLineEdit::textEdited,end,[&edited](const QString& text) { edited=text; });
			end->setFocus(Qt::OtherFocusReason);
			end->selectAll();
			for (const auto ch : value)
			{
				const int key=ch.toUpper().unicode();
				QKeyEvent press(QEvent::KeyPress,key,Qt::NoModifier,QString(ch));
				QApplication::sendEvent(end,&press);
				QKeyEvent release(QEvent::KeyRelease,key,Qt::NoModifier,QString(ch));
				QApplication::sendEvent(end,&release);
			}
			QObject::disconnect(connection);
			check(end->text()==value && edited==value,"Native end frame typing did not emit the authored draft");
		};
		for (const QString& bad : {QString("2"),QString("1"),QString("1000001"),QString("not a number")})
		{
			typeEnd(bad);
			fit->click();
			check(end->text()==bad && status->text().contains("valid end frame") && document()==initial &&
				keys()==baseKeys && selection()==beforeSelection && global::_app->history_amount==history &&
				!global::_app->project_changed && draftsPreserved("9"),"Native invalid fit modified authored values or drafts");
		}
		typeEnd("18");
		fit->click();
		check(document()==expected && keys()==baseKeys && selection()==beforeSelection &&
			global::_app->history_amount==history+1 && global::_app->history_pos==0 && global::_app->project_changed &&
			end->text()=="18" && endLabel->text().contains("18") && status->text().contains("Actual end: 18") &&
			draftsPreserved("2") && layers->currentItem()->data(Qt::UserRole).toString()==movedId,
			"Native retiming did not preserve exact other values or drafts");
		auto fittedSamples=[&](obj_timeline* cube) {
			check(sample(cube,7)==oldFade && sample(cube,10)==oldSeam && sample(cube,18)==100 &&
				sample(cube,19)==100,"Native fitted fade, cycle seam or end pose differs");
			sample(cube,7);
		};
		fittedSamples(target);
		check(project_save(scope) && !global::_app->project_changed && savedBase()==initialBase,
			"Native retiming save altered base keys");
		const auto noOpSelection=selection();
		fit->click();
		check(document()==expected && keys()==baseKeys && selection()==noOpSelection &&
			global::_app->history_amount==history+1 && global::_app->history_pos==0 && !global::_app->project_changed &&
			draftsPreserved("2") && status->text().contains("timing unchanged"),"Native repeat fit was not an exact no-op");
		action_toolbar_undo(scope);
		check(document()==initial && keys()==baseKeys && global::_app->history_pos==1 && global::_app->project_changed &&
			sample(target,12)==oldFade && sample(target,18)==oldSeam && sample(target,19)==oldLate,"Native retiming undo failed");
		action_toolbar_redo(scope);
		check(document()==expected && keys()==baseKeys && global::_app->history_pos==0 &&
			global::_app->history_amount==history+1 && global::_app->project_changed,"Native retiming redo failed");
		fittedSamples(target);
		check(project_save(scope) && !global::_app->project_changed && savedBase()==initialBase,"Native retiming final save failed");
		auto storedExpected=expected;
		auto storedTracks=storedExpected["tracks"].toArray();
		for (int i=0;i<storedTracks.size();++i)
		{
			auto track=storedTracks[i].toObject();
			track.remove("supported");
			storedTracks[i]=track;
		}
		storedExpected["tracks"]=storedTracks;
		const auto persisted=readSaved();
		AnimationLayerDocument decoded;
		check(persisted["animation_layers"].toObject()==storedExpected &&
			AnimationLayerJson::DecodeProject(persisted,decoded) && AnimationLayerJson::Encode(decoded)==storedExpected,
			"Native retiming serialized layer document differs");
		check(project_load(scope,StringType(file),true),"Native retiming reopen failed");
		auto* reopened=ObjTypeOpt(obj_timeline,save_id_find(StringType(targetSave)).ToInt());
		check(reopened && global::_app->project_tempo.ToReal()==48,"Native retiming reopened tempo or target differs");
		fittedSamples(reopened);
		check(document()==expected && !global::_app->project_changed &&
			project_save(scope) && savedBase()==initialBase && readSaved()["animation_layers"].toObject()==storedExpected,
			"Native retiming reopened authored document, pose or base keys differ");
		qApp->processEvents();
		check(!dialog || !dialog->isVisible(),"Native retiming panel survived project load");
		std::fprintf(stderr,"native layer fit end preserves exact timing, repeated fades, drafts, history and persistence\n");
		std::fflush(stderr);
	}

	static bool RunNativeLayerFitEndUiTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_LAYER_FIT_END_UI_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native layer retiming startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeLayerFitEndUi(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native layer retiming failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native layer retiming failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}


	static void CheckNativeLayerMoveToPlayheadUi(ScopeAny scope)
	{
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid(),"Native layer placement fixture directory failed");
		const QString file=directory.filePath("layer-placement.miproject");
		global::_app->project_folder=StringType(directory.path());
		global::_app->project_name=StringType("layer-placement");
		global::_app->project_file=StringType(file);
		auto createCube=[&]() -> obj_timeline* {
			const auto before=Object::GetAll(ID_obj_timeline);
			auto* bench=ObjTypeOpt(obj_bench_settings,global::_app->bench_settings);
			check(bench,"Native layer placement bench missing");
			const VarType oldTab=global::_app->bench_tab, oldPlace=global::_app->setting_place_new;
			bench->shape_type=e_shape_type_CUBE;
			global::_app->bench_tab=e_bench_tab_SHAPE;
			global::_app->setting_place_new=false;
			action_bench_create(scope,e_bench_button_CREATE);
			global::_app->bench_tab=oldTab;
			global::_app->setting_place_new=oldPlace;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl=ObjTypeOpt(obj_timeline,id); tl && tl->type==e_tl_type_CUBE)
						return tl;
			throw QString("Native layer placement cube missing");
		};
		auto* source=createCube();
		auto* target=createCube();
		check(source && target && source!=target,"Native independent layer placement cubes missing");
		if (source->parent!=global::_app->id) tl_set_parent(ScopeAny(source->id),global::_app->id);
		if (target->parent!=global::_app->id) tl_set_parent(ScopeAny(target->id),global::_app->id);
		check(source->parent==global::_app->id && target->parent==global::_app->id,"Native layer placement root cubes missing");
		const QString sourceSave=source->save_id.ToStr().QStr(),targetSave=target->save_id.ToStr().QStr();
		const std::array<IntType,9> channels{e_value_POS_X,e_value_POS_Y,e_value_POS_Z,
			e_value_ROT_X,e_value_ROT_Y,e_value_ROT_Z,e_value_SCA_X,e_value_SCA_Y,e_value_SCA_Z};
		auto keyAt=[&](obj_timeline* tl,double frame,double x) {
			obj_keyframe* key=nullptr;
			if (const auto* keys=FindList(tl->keyframe_list))
				for (const auto& item : keys->vec)
					if (auto* candidate=ObjTypeOpt(obj_keyframe,item.value.ToInt());
						candidate && candidate->position.ToReal()==frame)
						key=candidate;
			if (!key)
				key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(tl->id),RealType(frame)));
			check(key && key->position.ToReal()==frame,"Native layer placement key missing");
			const std::array<double,9> pose{x,0,0,0,0,0,1,1,1};
			for (int i=0;i<int(channels.size());++i) key->value[channels[i]]=RealType(pose[i]);
			key->value[e_value_TRANSITION]=StringType("linear");
			key->value[e_value_CHANNEL_CURVES]=StringType("");
			tl->animated=true;
		};
		keyAt(source,0,10);
		keyAt(source,8,26);
		keyAt(target,0,100);
		tl_update_list(scope);
		tl_update_values(ScopeAny(source->id));
		tl_update_values(ScopeAny(target->id));
		tl_update_matrix(scope);
		project_update_counts();
		global::_app->timeline_marker=RealType(4.5);
		app_update_animate(scope,false,null_,true);
		const double baseX=target->world_pos.Value(X_).ToReal();
		const double sourceX=source->world_pos.Value(X_).ToReal();
		check(baseX==100,"Native layer placement base pose invalid");
		auto action=[](const QString& name,const QJsonObject& args) {
			const auto result=ExecuteAnimationLayerAction(name,args);
			if (!result.ok()) throw result.error;
			return result.value;
		};
		const QString clipId=action("create_animation_layer_clip",{{"save_id",sourceSave},
			{"name","move clip"},{"start_frame",0},{"end_frame",8}})["clip_id"].toString();
		const auto movedId=action("set_animation_layer",{{"save_id",targetSave},{"clip_id",clipId},
			{"start_frame",0},{"speed",1},{"weight",0.5},{"mask",int(LayerPosition)},{"cycles",2},
			{"fade_in",1.0/3.0},{"fade_out",0.2},{"fade_curve","linear"}})["layer_id"].toString();
		const auto controlId=action("set_animation_layer",{{"save_id",targetSave},{"clip_id",clipId},
			{"start_frame",2.25},{"speed",0.75},{"weight",0.25},{"mask",int(LayerRotation)}})["layer_id"].toString();
		const auto unrelatedId=action("set_animation_layer",{{"save_id",sourceSave},{"clip_id",clipId},
			{"start_frame",7.125},{"enabled",false}})["layer_id"].toString();
		check(!clipId.isEmpty() && !movedId.isEmpty() && !controlId.isEmpty() && !unrelatedId.isEmpty(),
			"Native layer placement catalog or tracks missing");
		const double activeX=target->world_pos.Value(X_).ToReal();
		check(activeX<baseX && source->world_pos.Value(X_).ToReal()==sourceX,"Native layer placement animated pose missing");
		tl_deselect_all();
		tl_select(ScopeAny(target->id));
		app_update_tl_edit(scope);
		QueueAnimationLayerDialog();
		qApp->processEvents();
		QPointer<QDialog> dialog;
		for (auto* widget : QApplication::topLevelWidgets())
			if (widget->objectName()=="animationLayersDialog") dialog=qobject_cast<QDialog*>(widget);
		check(dialog && dialog->isVisible(),"Native layer placement panel missing");
		auto* layerList=dialog->findChild<QListWidget*>("layers");
		auto* start=dialog->findChild<QLineEdit*>("start");
		check(layerList && layerList->count()==2 && start,"Native layer placement controls missing");
		int row=-1;
		for (int i=0;i<layerList->count();++i)
			if (layerList->item(i)->data(Qt::UserRole).toString()==movedId) row=i;
		check(row==0,"Native layer placement authored order differs");
		layerList->setCurrentRow(row);
		auto* move=dialog->findChild<QPushButton*>("layerMoveToPlayhead");
		auto* status=dialog->findChild<QLabel*>("animationLayerStatus");
		auto* weight=dialog->findChild<QLineEdit*>("weight");
		auto* speed=dialog->findChild<QLineEdit*>("speed");
		auto* fadeIn=dialog->findChild<QLineEdit*>("fadeIn");
		auto* fadeOut=dialog->findChild<QLineEdit*>("fadeOut");
		auto* cycles=dialog->findChild<QSpinBox*>("cycles");
		auto* mute=dialog->findChild<QCheckBox*>("mute");
		auto* curve=dialog->findChild<QComboBox*>("fadeCurve");
		check(move && move->isVisible() && move->isEnabled() && status && weight && speed && fadeIn &&
			fadeOut && cycles && mute && curve,"Native layer placement action or fields missing");
		auto document=[&] { return action("list_animation_layers",{{"include_keys",true}}); };
		auto selection=[] {
			QVector<VarType> v{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* tl=ObjTypeOpt(obj_timeline,id))
					v << VarType(id) << VarType(tl->selected) << VarType(tl->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id)) v << VarType(id) << VarType(key->selected);
			return v;
		};
		auto keys=[&] {
			QVector<VarType> v;
			for (const auto* tl : {source,target})
			{
				const auto* list=FindList(tl->keyframe_list);
				check(list,"Native layer placement key list missing");
				v << tl->save_id << VarType(IntType(list->vec.size()));
				for (const auto& item : list->vec)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
					check(key,"Native layer placement base key missing");
					v << key->position;
					for (IntType n=0;n<e_value_amount;++n)
						v << tl_value_get_save_id(n,key->value.Value(n));
				}
			}
			return v;
		};
		tl_deselect_all();
		tl_select(ScopeAny(source->id));
		app_update_tl_edit(scope);
		check(action("set_animation_layer",{{"save_id",targetSave},{"layer_id",controlId},{"clip_id",clipId},
			{"start_frame",2.25},{"weight",0.3}})["changed"].toBool(),"Native stale layer fixture update failed");
		const auto staleDocument=document();
		const auto staleHistory=global::_app->history_amount;
		const auto staleSelection=selection(), baseKeys=keys();
		move->click();
		check(document()==staleDocument && global::_app->history_amount==staleHistory && selection()==staleSelection &&
			keys()==baseKeys && target->world_pos.Value(X_).ToReal()==activeX &&
			status->text().contains("Layer changed"),"Native stale layer placement mutated project");
		check(project_save(scope) && !global::_app->project_changed,"Native layer placement initial clean save failed");
		auto savedBase=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly),"Native layer placement saved project missing");
			const auto project=QJsonDocument::fromJson(saved.readAll()).object();
			QJsonObject base;
			for (const auto& entry : project["timelines"].toArray())
			{
				const auto tl=entry.toObject();
				const QString id=tl["id"].toString();
				if (id==sourceSave || id==targetSave)
					base[id]=QJsonObject{{"defaults",tl["default_values"]},{"keyframes",tl["keyframes"]}};
			}
			check(base.size()==2,"Native layer placement serialized base cubes missing");
			return base;
		};
		const auto initialBase=savedBase(), initial=document();
		const auto beforeSelection=selection();
		const auto history=global::_app->history_amount;
		check(global::_app->history_pos==0 && !global::_app->project_changed && layerList->currentItem() &&
			layerList->currentItem()->data(Qt::UserRole).toString()==movedId && source->selected && !target->selected,
			"Native layer placement pin or initial state missing");
		QJsonObject expected=initial;
		auto tracks=initial["tracks"].toArray();
		int changedRows=0;
		for (int t=0;t<tracks.size();++t)
		{
			auto track=tracks[t].toObject();
			if (track["target"].toString()!=targetSave) continue;
			auto layers=track["layers"].toArray();
			check(layers.size()==2,"Native layer placement target stack differs");
			for (int i=0;i<layers.size();++i)
			{
				auto layer=layers[i].toObject();
				if (layer["id"].toString()!=movedId) continue;
				check(i==0 && layer["start"].toDouble()==0 && layer["fade_in"].toDouble()==1.0/3.0,
					"Native layer placement exact source values missing");
				layer["start"]=4.5;
				layers[i]=layer;
				++changedRows;
			}
			track["layers"]=layers;
			tracks[t]=track;
		}
		expected["tracks"]=tracks;
		check(changedRows==1,"Native layer placement expected document invalid");
		start->setText("123");
		weight->setText("0.9");
		speed->setText("2.5");
		fadeIn->setText("99");
		fadeOut->setText("1");
		cycles->setValue(4);
		mute->setChecked(true);
		curve->setCurrentIndex(curve->findData(QString("smoothstep")));
		auto draftsPreserved=[&] {
			return start->text()=="4.5" && weight->text()=="0.9" && speed->text()=="2.5" &&
				fadeIn->text()=="99" && fadeOut->text()=="1" && cycles->value()==4 && mute->isChecked() &&
				curve->currentData().toString()=="smoothstep";
		};
		move->click();
		check(document()==expected && keys()==baseKeys && selection()==beforeSelection &&
			global::_app->history_amount==history+1 && global::_app->history_pos==0 && global::_app->project_changed &&
			target->world_pos.Value(X_).ToReal()==baseX && source->world_pos.Value(X_).ToReal()==sourceX &&
			draftsPreserved() && layerList->currentItem()->data(Qt::UserRole).toString()==movedId,
			"Native exact playhead placement or draft isolation failed");
		check(project_save(scope) && !global::_app->project_changed && savedBase()==initialBase,
			"Native layer placement altered saved authored base keys");
		const auto noOpHistory=global::_app->history_amount;
		const auto noOpSelection=selection();
		move->click();
		check(document()==expected && keys()==baseKeys && selection()==noOpSelection && !global::_app->project_changed &&
			global::_app->history_amount==noOpHistory && global::_app->history_pos==0 && draftsPreserved() &&
			status->text().contains("already starts"),"Native repeat placement was not an exact clean no-op");
		action_toolbar_undo(scope);
		check(document()==initial && keys()==baseKeys && target->world_pos.Value(X_).ToReal()==activeX &&
			global::_app->history_pos==1 && global::_app->project_changed,"Native layer placement undo failed");
		action_toolbar_redo(scope);
		check(document()==expected && keys()==baseKeys && target->world_pos.Value(X_).ToReal()==baseX &&
			global::_app->history_pos==0 && global::_app->project_changed,"Native layer placement redo failed");
		check(project_save(scope) && !global::_app->project_changed && savedBase()==initialBase,
			"Native layer placement redo altered serialized base keys");
		auto storedExpected=expected;
		auto storedTracks=storedExpected["tracks"].toArray();
		for (int i=0;i<storedTracks.size();++i)
		{
			auto track=storedTracks[i].toObject();
			track.remove("supported");
			storedTracks[i]=track;
		}
		storedExpected["tracks"]=storedTracks;
		auto readLayerProject=[&] {
			QFile saved(file);
			check(saved.open(QIODevice::ReadOnly),"Native layer placement saved project unavailable");
			QJsonParseError error;
			const auto parsed=QJsonDocument::fromJson(saved.readAll(),&error);
			check(error.error==QJsonParseError::NoError && parsed.isObject(),"Native layer placement saved project invalid");
			return parsed.object();
		};
		const auto persisted=readLayerProject();
		const auto stored=persisted["animation_layers"].toObject();
		std::fprintf(stderr,"layer placement persistence format=%d version=%d\n",
			persisted["format"].toInt(),stored["version"].toInt());
		if (stored!=storedExpected)
			std::fprintf(stderr,"layer placement serialized mismatch expected=%s actual=%s\n",
				QJsonDocument(storedExpected).toJson(QJsonDocument::Compact).constData(),
				QJsonDocument(stored).toJson(QJsonDocument::Compact).constData());
		check(stored==storedExpected,"Native layer placement serialized document differs");
		AnimationLayerDocument decoded;
		check(AnimationLayerJson::DecodeProject(persisted,decoded),"Native layer placement saved document rejected by decoder");
		check(AnimationLayerJson::Encode(decoded)==storedExpected,"Native layer placement decoded document changed authored fields");
		check(project_load(scope,StringType(file),true),"Native layer placement project load rejected");
		check(!global::_app->project_changed,"Native layer placement reopened project unexpectedly dirty");
		auto* reopened=ObjTypeOpt(obj_timeline,save_id_find(StringType(targetSave)).ToInt());
		check(reopened,"Native layer placement target lost on load");
		global::_app->timeline_marker=RealType(4.5);
		app_update_animate(scope,false,null_,true);
		const auto reopenedDocument=document();
		if (reopenedDocument!=expected)
			std::fprintf(stderr,"layer placement evaluated reopen mismatch expected=%s actual=%s\n",
				QJsonDocument(expected).toJson(QJsonDocument::Compact).constData(),
				QJsonDocument(reopenedDocument).toJson(QJsonDocument::Compact).constData());
		check(reopenedDocument==expected && !global::_app->project_changed &&
			reopened->world_pos.Value(X_).ToReal()==baseX,"Native evaluated layer placement catalog, support or initial pose differs");
		global::_app->timeline_marker=RealType(9);
		app_update_animate(scope,false,null_,true);
		check(reopened->world_pos.Value(X_).ToReal()==activeX && document()==expected && !global::_app->project_changed,
			"Native reopened layer placement active pose differs");
		global::_app->timeline_marker=RealType(4.5);
		app_update_animate(scope,false,null_,true);
		check(reopened->world_pos.Value(X_).ToReal()==baseX && project_save(scope) && savedBase()==initialBase &&
			document()==expected && !global::_app->project_changed,"Native layer placement reopened pose or persisted base differs");
		check(readLayerProject()["animation_layers"].toObject()==storedExpected,"Native layer placement canonical resave changed authored document");
		qApp->processEvents();
		check(!dialog || !dialog->isVisible(),"Native layer placement panel survived project load");
		std::fprintf(stderr,"native layer playhead placement preserves exact fractional start, drafts, tracks, pose and history\n");
		std::fflush(stderr);
	}

	static bool RunNativeLayerMoveToPlayheadUiTest()
	{
		static const bool enabled=qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_LAYER_PLAYHEAD_UI_TEST")==1;
		static bool done=false;
		static QElapsedTimer deadline;
		if (!enabled) return false;
		if (done) return true;
		if (!deadline.isValid()) deadline.start();
		if (deadline.elapsed()>90000)
		{
			done=true;
			std::fprintf(stderr,"native layer playhead startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready) return true;
		done=true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeLayerMoveToPlayheadUi(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native layer playhead failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native layer playhead failed: %s\n",error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	BoolType ApplyLightGoboCenterCrop(obj_timeline* light);
	BoolType ApplyLightGoboLocalRoll(obj_timeline* light, BoolType enabled);

	static void CheckNativeGoboCenterCrop(ScopeAny scope)
	{
		auto check=[](bool ok, const QString& error) { if (!ok) throw error; };
		QTemporaryDir directory;
		check(directory.isValid() && QDir(directory.path()).mkpath("source") &&
			QDir(directory.path()).mkpath("project"), "Native gobo crop fixture directory failed");
		const QString folder=directory.filePath("project"), file=directory.filePath("project/gobo-crop.miproject");
		const QString source=directory.filePath("source/circle.png"), local=directory.filePath("project/circle.png");
		global::_app->project_folder=StringType(folder);
		global::_app->project_name=StringType("gobo-crop");
		global::_app->project_file=StringType(file);
		QImage image(64,32,QImage::Format_RGBA8888);
		for (int y=0; y<32; ++y)
			for (int x=0; x<64; ++x)
			{
				const double dx=x+.5-32, dy=y+.5-16;
				image.setPixelColor(x,y,dx*dx+dy*dy<=49 ? QColor(Qt::white) : QColor(Qt::black));
			}
		check(image.save(source), "Native gobo fixture source image failed");
		auto read=[&](const QString& path) {
			QFile input(path);
			check(input.open(QIODevice::ReadOnly), "Native gobo file unavailable");
			return input.readAll();
		};
		const auto bytes=read(source);
		const auto existing=Object::GetAll(ID_obj_resource);
		action_res_image_load(scope,StringType(source),e_res_type_TEXTURE);
		obj_resource* resource=nullptr;
		for (IntType id : Object::GetAll(ID_obj_resource))
			if (!existing.contains(id))
			{
				check(!resource, "Native gobo imported extra resource");
				resource=ObjTypeOpt(obj_resource,id);
			}
		check(resource && resource->ready && resource->texture>0 && texture_width(resource->texture)==64 &&
			texture_height(resource->texture)==32 && read(local)==bytes, "Native gobo resource or dimensions invalid");
		const QString resourceSave=resource->save_id.ToStr().QStr();
		auto create=[&](IntType type) {
			auto* light=ObjTypeOpt(obj_timeline,new_tl(type));
			check(light && light->animated, "Native gobo light fixture missing");
			return light;
		};
		auto* point=create(e_tl_type_POINT_LIGHT);
		auto* spot=create(e_tl_type_SPOT_LIGHT);
		auto* rect=create(e_tl_type_AREA_LIGHT);
		auto* disk=create(e_tl_type_AREA_LIGHT);
		disk->area_disk=true;
		const QString pointSave=point->save_id.ToStr().QStr(), spotSave=spot->save_id.ToStr().QStr(),
			rectSave=rect->save_id.ToStr().QStr(), diskSave=disk->save_id.ToStr().QStr();
		const std::array<IntType,4> channels{e_value_LIGHT_SPOT_GOBO_H_OFFSET,e_value_LIGHT_SPOT_GOBO_V_OFFSET,
			e_value_LIGHT_SPOT_GOBO_H_REPEAT,e_value_LIGHT_SPOT_GOBO_V_REPEAT};
		using Crop=std::array<RealType,4>;
		const Crop original{.125,.125,.75,.75}, neutral{0,0,1,1};
		const Crop square{.25,0,.5,1}, wide{0,.25,1,.5}, fractional{.32143,0,.35714,1};
		auto keyAt=[&](obj_timeline* light, RealType frame, RealType width, RealType height, bool textured, const Crop& crop) {
			auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(light->id),frame));
			check(key && key->position.ToReal()==frame, "Native gobo key missing");
			key->value[e_value_TEXTURE_OBJ]=textured ? VarType(resource->id) : VarType(null_);
			key->value[e_value_LIGHT_STRENGTH]=RealType(.75);
			key->value[e_value_LIGHT_COLOR]=make_color_rgb(224,192,160);
			key->value[e_value_LIGHT_RANGE]=IntType(200);
			key->value[e_value_ROT_X]=IntType(35);
			key->value[e_value_ROT_Z]=IntType(20);
			if (light->type==e_tl_type_AREA_LIGHT)
			{
				key->value[e_value_LIGHT_AREA_SIZE_X]=width;
				key->value[e_value_LIGHT_AREA_SIZE_Z]=height;
			}
			for (int n=0; n<4; ++n)
				key->value[channels[n]]=crop[n];
			key->value[e_value_TRANSITION]=StringType("linear");
			return key;
		};
		auto* invalid=keyAt(point,0,0,0,false,neutral);
		auto* spotKey=keyAt(spot,0,80,80,true,original);
		auto* missing=keyAt(spot,10,80,80,false,original);
		auto* squareKey=keyAt(rect,0,80,80,true,original);
		auto* wideKey=keyAt(rect,10,80,20,true,original);
		auto* fractionKey=keyAt(rect,15,50,70,true,original);
		auto* matched=keyAt(rect,20,80,40,true,neutral);
		auto* degenerate=keyAt(rect,30,0,80,true,original);
		auto* diskKey=keyAt(disk,0,80,20,true,original);
		tl_update_list(scope);
		for (auto* light : {point,spot,rect,disk}) tl_update_values(ScopeAny(light->id));
		tl_update_matrix(scope);
		project_update_counts();
		auto select=[&](obj_keyframe* key) {
			tl_deselect_all();
			global::_app->timeline_marker=key->position;
			tl_keyframe_select(key->id);
			app_update_tl_edit(scope);
		};
		auto authored=[&](IntType overrideKey=null_, const Crop& crop=Crop{}, IntType rollKey=null_, BoolType roll=false) {
			QVector<VarType> result;
			for (const QString& save : {pointSave,spotSave,rectSave,diskSave})
			{
				const auto* light=ObjTypeOpt(obj_timeline,save_id_find(StringType(save)).ToInt());
				check(light, "Native gobo light lost");
				const auto* keys=FindList(light->keyframe_list);
				check(keys, "Native gobo light key list lost");
				result << VarType(light->save_id) << VarType(light->type) << VarType(light->area_disk)
					<< VarType(light->shadows) << VarType(light->realistic_falloff)
					<< VarType(light->hide) << VarType(light->lock) << VarType(IntType(keys->vec.size()));
				for (const auto& item : keys->vec)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,item.value.ToInt());
					check(key, "Native gobo key lost");
					result.append(key->position);
					for (IntType v=0; v<e_value_amount; ++v)
					{
						VarType value=key->value.Value(v);
						if (key->id==overrideKey)
							for (int n=0; n<4; ++n)
								if (v==channels[n]) value=crop[n];
						if (key->id==rollKey && v==e_value_LIGHT_SPOT_GOBO_LOCAL_ROLL) value=roll;
						result.append(tl_value_get_save_id(v,value));
					}
				}
			}
			return result;
		};
		auto selection=[] {
			QVector<VarType> result{global::_app->timeline_marker,global::tl_edit,global::tl_edit_amount};
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (const auto* light=ObjTypeOpt(obj_timeline,id))
					result << VarType(id) << VarType(light->selected) << VarType(light->keyframe_select_amount);
			for (IntType id : Object::GetAll(ID_obj_keyframe))
				if (const auto* key=ObjTypeOpt(obj_keyframe,id))
					result << VarType(id) << VarType(key->selected);
			return result;
		};
		auto state=[&] {
			auto result=selection();
			result << VarType(global::_app->history_amount) << VarType(global::_app->history_pos)
				<< VarType(global::_app->project_changed) << VarType(global::_app->timeline_record_keyframes);
			return result;
		};
		auto reject=[&](obj_timeline* light) {
			const auto before=state(), values=authored();
			check(!ApplyLightGoboCenterCrop(light) && state()==before && authored()==values,
				"Rejected native gobo crop mutated editor or keys");
		};
		tl_deselect_all();
		reject(spot);
		select(invalid);
		invalid->value[e_value_TEXTURE_OBJ]=resource->id;
		reject(point);
		invalid->value[e_value_TEXTURE_OBJ]=null_;
		select(missing);
		reject(spot);
		missing->value[e_value_TEXTURE_OBJ]=global::mc_res;
		reject(spot);
		missing->value[e_value_TEXTURE_OBJ]=null_;
		select(spotKey);
		resource->ready=false;
		reject(spot);
		resource->ready=true;
		select(squareKey);
		tl_keyframe_select(wideKey->id);
		app_update_tl_edit(scope);
		reject(rect);
		select(squareKey);
		tl_keyframe_select(spotKey->id);
		app_update_tl_edit(scope);
		reject(rect);
		select(squareKey);
		global::_app->timeline_marker=IntType(10);
		reject(rect);
		select(matched);
		reject(rect);
		select(degenerate);
		reject(rect);
		select(squareKey);
		check(project_save(scope) && !global::_app->project_changed, "Native gobo initial save failed");
		auto savedKeys=[&] {
			QJsonParseError error;
			const auto project=QJsonDocument::fromJson(read(file),&error);
			check(error.error==QJsonParseError::NoError && project.isObject(), "Native gobo save invalid");
			QJsonObject result;
			for (const auto& entry : project.object()["timelines"].toArray())
			{
				const auto row=entry.toObject();
				const QString id=row["id"].toString();
				if (id==pointSave || id==spotSave || id==rectSave || id==diskSave)
				{
					check(row["default_values"].isObject() && row["keyframes"].isObject(), "Native gobo serialized keys missing");
					result[id]=QJsonObject{{"defaults",row["default_values"]},{"keyframes",row["keyframes"]},
						{"area_disk",row["area_disk"]},{"shadows",row["shadows"]},{"realistic_falloff",row["realistic_falloff"]},
						{"hide",row["hide"]},{"lock",row["lock"]}};
				}
			}
			check(result.size()==4, "Native gobo saved lights missing");
			result["resources"]=project.object()["resources"];
			return result;
		};
		auto expected=savedKeys();
		auto rejectRoll=[&](obj_timeline* light, BoolType enabled) {
			const auto before=state(), values=authored();
			check(!ApplyLightGoboLocalRoll(light,enabled) && state()==before && authored()==values,
				"Rejected native gobo local roll mutated editor or keys");
		};
		select(squareKey);
		rejectRoll(rect,true);
		select(missing);
		rejectRoll(spot,true);
		select(spotKey);
		rejectRoll(spot,false);
		const auto rollBefore=authored(), rollAfter=authored(null_,Crop{},spotKey->id,true), rollSelection=selection();
		const auto rollHistory=global::_app->history_amount;
		global::_app->timeline_record_keyframes=true;
		check(ApplyLightGoboLocalRoll(spot,true) && global::_app->timeline_record_keyframes &&
			authored()==rollAfter && selection()==rollSelection && global::_app->history_amount==rollHistory+1 &&
			global::_app->history_pos==0 && global::_app->project_changed,"Native gobo local roll grouped edit failed");
		global::_app->timeline_record_keyframes=false;
		rejectRoll(spot,true);
		action_toolbar_undo(scope);
		check(authored()==rollBefore && global::_app->history_pos==1,"Native gobo local roll undo failed");
		action_toolbar_redo(scope);
		check(authored()==rollAfter && global::_app->history_pos==0,"Native gobo local roll redo failed");
		auto expectedRoll=expected;
		auto rollRow=expectedRoll[spotSave].toObject();
		auto rollFrames=rollRow["keyframes"].toObject();
		auto rollFrame=rollFrames["0"].toObject();
		check(!rollFrame.contains("LIGHT_SPOT_GOBO_LOCAL_ROLL") &&
			!rollRow["defaults"].toObject().contains("LIGHT_SPOT_GOBO_LOCAL_ROLL"),"Legacy gobo roll default was persisted");
		rollFrame["LIGHT_SPOT_GOBO_LOCAL_ROLL"]=true;
		rollFrames["0"]=rollFrame;
		rollRow["keyframes"]=rollFrames;
		expectedRoll[spotSave]=rollRow;
		check(project_save(scope) && !global::_app->project_changed && savedKeys()==expectedRoll,
			"Native gobo local roll changed unrelated saved values");
		check(ApplyLightGoboLocalRoll(spot,false) && authored()==rollBefore && project_save(scope) &&
			!global::_app->project_changed && savedKeys()==expected,"Native gobo local roll false did not restore canonical legacy save");
		std::fprintf(stderr,"native gobo local roll action preserves selected key, exact history and default omission\n");
		struct Edit { obj_timeline* light; obj_keyframe* key; QString id; Crop crop; };
		const Edit edits[]{{rect,squareKey,rectSave,square},{rect,wideKey,rectSave,wide},
			{rect,fractionKey,rectSave,fractional},{disk,diskKey,diskSave,square},{spot,spotKey,spotSave,square}};
		const char* fields[]{"LIGHT_SPOT_GOBO_H_OFFSET","LIGHT_SPOT_GOBO_V_OFFSET",
			"LIGHT_SPOT_GOBO_H_REPEAT","LIGHT_SPOT_GOBO_V_REPEAT"};
		for (const auto& edit : edits)
		{
			select(edit.key);
			const auto before=authored(), after=authored(edit.key->id,edit.crop), beforeSelection=selection();
			const auto history=global::_app->history_amount;
			global::_app->timeline_record_keyframes=true;
			check(ApplyLightGoboCenterCrop(edit.light) && global::_app->timeline_record_keyframes &&
				authored()==after && selection()==beforeSelection && global::_app->history_amount==history+1 &&
				global::_app->history_pos==0 && global::_app->project_changed, "Native gobo crop values or recording isolation failed");
			global::_app->timeline_record_keyframes=false;
			reject(edit.light);
			action_toolbar_undo(scope);
			check(authored()==before && global::_app->history_pos==1, "Native gobo grouped undo failed");
			action_toolbar_redo(scope);
			check(authored()==after && global::_app->history_pos==0, "Native gobo grouped redo failed");
			auto row=expected[edit.id].toObject();
			auto frames=row["keyframes"].toObject();
			const QString frame=QString::number(qlonglong(edit.key->position.ToInt()));
			auto key=frames[frame].toObject();
			for (int n=0; n<4; ++n)
			{
				check(key[fields[n]].isDouble() && !row["defaults"].toObject().contains(fields[n]),
					"Native gobo fixture unexpected saved defaults");
				if (edit.crop[n]==neutral[n]) key.remove(fields[n]);
				else key[fields[n]]=edit.crop[n];
			}
			frames[frame]=key;
			row["keyframes"]=frames;
			expected[edit.id]=row;
		}
		check(project_save(scope) && !global::_app->project_changed && savedKeys()==expected && read(local)==bytes,
			"Native gobo crop serialized unrelated values or resource bytes changed");
		check(project_load(scope,StringType(file),true) && !global::_app->project_changed, "Native gobo reopen failed");
		check(save_id_find(StringType(resourceSave))!=null_ && project_save(scope) &&
			!global::_app->project_changed && savedKeys()==expected && read(local)==bytes,
			"Native gobo canonical reopen changed crop or resource");
		std::fprintf(stderr,"native gobo center crop preserves authored channels, texture aspect, grouped history and canonical persistence passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeKeyframePasteTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_KEYFRAME_PASTE_TEST") == 1;
		static bool done = false;
		static QElapsedTimer deadline;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
		{
			done = true;
			std::fprintf(stderr, "native keyframe paste startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		done = true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeLightStrengthStops(scope);
			project_reset(scope);
			CheckNativeGoboCenterCrop(scope);
			project_reset(scope);
			CheckNativeKeyframePaste(scope);
			project_reset(scope);
			CheckNativeKeyframeCut(scope);
			project_reset(scope);
			CheckNativeTimelineRemoveHistory(scope);
			project_reset(scope);
			CheckNativeDistortionHistory(scope);
			project_reset(scope);
			CheckNativeParticlePathHistory(scope);
			project_reset(scope);
			CheckNativeParticleSpriteHistory(scope);
			project_reset(scope);
			CheckNativeParticleTypeHistory(scope);
			project_reset(scope);
			CheckNativeResourceFormatHistory(scope);
			project_reset(scope);
			CheckNativeImageImportReplay(scope);
			project_reset(scope);
			CheckNativeSaveAsMedia(scope);
			project_reset(scope);
			CheckNativeBlockRescale(scope);
			project_reset(scope);
			CheckNativeHistoryDirtySave(scope);
			project_reset(scope);
			CheckNativeSubtreeVisibilityLock(scope);
			project_reset(scope);
			CheckNativePlanarMirrorHistory(scope);
			project_reset(scope);
			CheckNativeRejectedAssetHistory(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native keyframe paste failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "native keyframe paste failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void CheckNativeResetTemplate(ScopeAny appScope)
	{
		auto createCube = [&]() -> IntType
		{
			const auto before = Object::GetAll(ID_obj_timeline);
			obj_bench_settings* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
			if (!bench)
				throw QString("native template fixture missing bench");
			const VarType oldTab = global::_app->bench_tab;
			const VarType oldPlace = global::_app->setting_place_new;
			bench->shape_type = e_shape_type_CUBE;
			global::_app->bench_tab = e_bench_tab_SHAPE;
			global::_app->setting_place_new = false;
			action_bench_create(appScope, e_bench_button_CREATE);
			global::_app->bench_tab = oldTab;
			global::_app->setting_place_new = oldPlace;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
				{
					obj_timeline* timeline = ObjTypeOpt(obj_timeline, id);
					if (timeline && ObjTypeOpt(obj_template, timeline->temp.ToInt()))
						return id;
				}
			throw QString("native template fixture did not create a cube");
		};
		auto linkCamera = [&](IntType target) -> IntType
		{
			const IntType camera = new_tl(e_tl_type_CAMERA);
			const IntType id = tl_keyframe_add(ScopeAny(camera), 10);
			obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
			if (!key || key->position.ToInt() != 10)
				throw QString("native template fixture missing keyframe");
			key->value[e_value_POS_X] = IntType(37);
			key->value[e_value_LOOK_AT_TARGET] = target;
			return id;
		};

		const IntType doomedCube = createCube();
		const IntType doomedKey = linkCamera(doomedCube);
		project_reset(appScope);
		if (ObjTypeOpt(obj_timeline, doomedCube) || ObjTypeOpt(obj_keyframe, doomedKey))
			throw QString("native reset left doomed timelines or keyframes alive");

		const IntType cube = createCube();
		obj_timeline* target = ObjTypeOpt(obj_timeline, cube);
		if (!target)
			throw QString("native ordinary template fixture missing target");
		const IntType temp = target->temp.ToInt();
		obj_template* library = ObjTypeOpt(obj_template, temp);
		if (!library)
			throw QString("native ordinary template fixture missing library object");
		const VarType cubeSave = target->save_id;
		const VarType tempSave = library->save_id;
		const IntType keyId = linkCamera(cube);
		obj_keyframe* key = ObjTypeOpt(obj_keyframe, keyId);
		const IntType camera = key->timeline.ToInt();
		tl_update_list(appScope);
		tl_update_values(ScopeAny(camera));
		tl_update_matrix(appScope);
		app_update_tl_edit(appScope);
		project_update_counts();
		history_clear(appScope);

		auto checkSurvivor = [&](const VarType& expected)
		{
			obj_keyframe* live = ObjTypeOpt(obj_keyframe, keyId);
			if (!live || live->timeline != camera || live->position != IntType(10) ||
				live->value.Value(e_value_POS_X) != IntType(37) ||
				live->value.Value(e_value_LOOK_AT_TARGET) != expected)
				throw QString("native ordinary template removal changed survivor or left stale keyframe reference");
		};
		checkSurvivor(cube);
		global::temp_edit = temp;
		action_lib_remove(appScope);
		if (save_id_find(cubeSave) != null_ || save_id_find(tempSave) != null_)
			throw QString("native ordinary template removal left target alive");
		checkSurvivor(null_);
		action_toolbar_undo(appScope);
		const VarType restoredCube = save_id_find(cubeSave);
		const VarType restoredTemp = save_id_find(tempSave);
		if (restoredCube == null_ || restoredTemp == null_)
			throw QString("native ordinary template undo did not restore target");
		obj_keyframe* survivor = ObjTypeOpt(obj_keyframe, keyId);
		if (!survivor)
			throw QString("native ordinary template undo lost survivor");
		survivor->value[e_value_LOOK_AT_TARGET] = restoredCube;
		checkSurvivor(restoredCube);
		action_toolbar_redo(appScope);
		if (save_id_find(cubeSave) != null_ || save_id_find(tempSave) != null_)
			throw QString("native ordinary template redo left target alive");
		checkSurvivor(null_);
		std::fprintf(stderr, "native reset scope and ordinary template removal/undo/redo passed\n");
		std::fflush(stderr);
	}

	static bool RunNativeResetTemplateTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_RESET_TEMPLATE_TEST") == 1;
		static bool done = false;
		static QElapsedTimer deadline;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
		{
			done = true;
			std::fprintf(stderr, "native reset template startup timeout\n");
			qApp->exit(1);
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::_app->window_state != "" ||
			global::mc_res == null_ || !World::preview)
			return true;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		done = true;
		try
		{
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			CheckNativeResetTemplate(scope);
			project_reset(scope);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native reset template failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr, "native reset template failed: %s\n", error.what());
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	bool RunNativeGradeFileUiTest();
	bool RunNativeShaderGraphUiTest();
	bool RunNativeCameraLensUiTest();
	bool RunNativeMaterialMapInspectorTest();


	static bool RunNativeViewportExportStateTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_VIEWPORT_EXPORT_STATE_TEST") == 1;
		static QTemporaryDir directory;
		static QElapsedTimer deadline;
		static int phase = 0, scenario = 0;
		static QString project, cameraSaveId, output, secondOutput;
		static QByteArray source;
		static IntType cameraId = null_;
		static QVector<IntType> viewState;
		static RealType marker;
		static IntType activeCamera;
		static BoolType selected;
		static bool sawBetween = false;
		if (!enabled)
			return false;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto fail = [&](const QString& error) {
			std::fprintf(stderr, "native viewport export state failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		if (deadline.elapsed() > 180000)
		{
			fail(QString("timeout phase %1 scenario %2").arg(phase).arg(scenario));
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::mc_res == null_)
			return true;
		auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		if (!App || !App->mainWindow || !App->mcpServer || !directory.isValid())
		{
			fail("missing native editor or fixture directory");
			return true;
		}
		ScopeAny scope(global::_app->id);
		auto dialog = [] {
			for (QWidget* widget : QApplication::topLevelWidgets())
				if (widget->objectName() == "renderQueueDialog")
					return qobject_cast<QDialog*>(widget);
			return static_cast<QDialog*>(nullptr);
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("could not read fixture file");
			return file.readAll();
		};
		auto* main = ObjTypeOpt(obj_view, global::_app->view_main);
		auto* second = ObjTypeOpt(obj_view, global::_app->view_second);
		if (!main || !second)
			return true;
		auto projection = [&] {
			return QVector<IntType>{main->camera.ToInt(), second->camera.ToInt(),
				main->aspect_ratio.ToInt(), second->aspect_ratio.ToInt(),
				main->show.ToInt(), second->show.ToInt(),
				main->fog.ToInt(), second->fog.ToInt(),
				main->effects.ToInt(), second->effects.ToInt(),
				main->gizmos.ToInt(), second->gizmos.ToInt()};
		};
		try
		{
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				project_reset(scope);
				const QString folder = QDir(directory.path()).filePath("project");
				if (!QDir().mkpath(folder))
					throw QString("could not create project");
				global::_app->project_name = StringType("viewport-export");
				global::_app->project_video_width = IntType(96);
				global::_app->project_video_height = IntType(64);
				global::_app->project_tempo = IntType(30);
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(QDir(folder).filePath("viewport-export.miproject"));
				cameraId = new_tl(e_tl_type_CAMERA);
				auto* camera = ObjTypeOpt(obj_timeline, cameraId);
				if (!camera)
					throw QString("missing fixture camera");
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				tl_deselect_all();
				tl_select(ScopeAny(cameraId));
				app_update_tl_edit(scope);
				global::_app->timeline_marker = IntType(3);
				app_update_animate(scope, false, null_, true);
				if (!project_save(scope))
					throw QString("could not save project");
				cameraSaveId = camera->save_id.ToStr().QStr();
				project = QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath();
				source = read(project);
				script_execute(scope, {ID_action_show_render_queue});
				phase = 1;
				return true;
			}
			if (scenario == 4 && phase == 2)
			{
				if (!lastExport.Active())
					return true;
				if (main->renderer != e_renderer_STANDARD)
					throw QString("preview pressure not suspended during direct sequence");
				second->show = true;
				global::_app->setting_view_second_show = true;
				view_toggle_render(scope);
				if (second->renderer != e_renderer_REALISTIC || main->renderer != e_renderer_STANDARD)
					throw QString("deliberate secondary viewport toggle failed");
				viewState = projection();
				phase = 3;
				return true;
			}
			if (scenario == 4 && phase == 3)
			{
				if (lastExport.Active() || global::_app->window_state != "")
					return true;
				phase = 4;
				return true;
			}
			auto* window = dialog();
			if (scenario == 4 && (!window || !window->isVisible()))
			{
				if (lastExport.Active() || global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				script_execute(scope, {ID_action_show_render_queue});
				return true;
			}
			if (!window || !window->isVisible())
				throw QString("missing native queue dialog");
			auto* cameras = window->findChild<QComboBox*>("queueCamera");
			auto* path = window->findChild<QLineEdit*>("queueOutput");
			auto* width = window->findChild<QSpinBox*>("queueWidth");
			auto* height = window->findChild<QSpinBox*>("queueHeight");
			auto* fps = window->findChild<QSpinBox*>("queueFps");
			auto* end = window->findChild<QDoubleSpinBox*>("queueEndFrame");
			auto* renderer = window->findChild<QComboBox*>("queueRenderer");
			auto* samples = window->findChild<QSpinBox*>("queueSamples");
			auto* add = window->findChild<QPushButton*>("queueAdd");
			auto* run = window->findChild<QPushButton*>("queueRun");
			auto* cancel = window->findChild<QPushButton*>("queueCancel");
			auto* clear = window->findChild<QPushButton*>("queueClear");
			auto* table = window->findChild<QTableWidget*>("queueJobs");
			auto* sequenceFolder = window->findChild<QLineEdit*>("sequenceFolder");
			auto* sequenceExport = window->findChild<QPushButton*>("sequenceExport");
			if (!cameras || !path || !width || !height || !fps || !end || !renderer ||
				!samples || !add || !run || !cancel || !clear || !table || !sequenceFolder || !sequenceExport)
				throw QString("missing queue controls");
			if (phase == 1)
			{
				if (!add->isEnabled() || global::_app->popup_current != null_)
					return true;
				if (table->rowCount())
					throw QString("unexpected queued jobs");
				const int index = cameras->findData(cameraSaveId);
				if (index < 0)
					throw QString("camera missing from saved project");
				cameras->setCurrentIndex(index);
				const bool secondary = scenario == 1;
				second->show = secondary;
				global::_app->setting_view_second_show = secondary;
				main->renderer = secondary ? e_renderer_QUICK : e_renderer_STANDARD;
				second->renderer = secondary ? e_renderer_STANDARD : (scenario == 0 ? e_renderer_QUICK : e_renderer_STANDARD);
				view_toggle_render(scope);
				if ((!secondary && main->renderer != e_renderer_REALISTIC) ||
					(secondary && second->renderer != e_renderer_REALISTIC))
					throw QString("native render toggle did not enable realistic viewport");
				if (secondary ? main->renderer != e_renderer_QUICK :
					second->renderer != (scenario == 0 ? e_renderer_QUICK : e_renderer_STANDARD))
					throw QString("native toggle changed other viewport");
				viewState = projection();
				marker = global::_app->timeline_marker.ToReal();
				activeCamera = global::_app->timeline_camera.ToInt();
				selected = ObjTypeOpt(obj_timeline,cameraId)->selected;
				if (scenario == 3)
				{
					output = QDir(directory.path()).filePath("direct-still.png");
					global::_app->export_filename = StringType(output);
					static_cast<obj_popup*>(Obj(global::_app->popup_exportimage))->renderer = e_renderer_QUICK;
					global::render_hidden = false;
					global::render_background = true;
					global::render_watermark = false;
					export_start(scope, StringType("export_image"));
					if (!lastExport.Active() || lastExport.queueStarted || lastExport.type != "image")
						throw QString("native direct still did not start");
					phase = 3;
					return true;
				}
				width->setValue(scenario == 0 ? 96 : 192);
				height->setValue(scenario == 0 ? 64 : 128);
				fps->setValue(30);
				end->setValue(scenario == 0 ? 12 : scenario == 4 ? 30 : 120);
				renderer->setCurrentIndex(renderer->findData(QString(scenario == 0 ? "quick" : "realistic")));
				if (scenario != 0)
					samples->setValue(2);
				if (scenario == 4)
				{
					output = QDir(directory.path()).filePath("direct-toggle-sequence");
					sequenceFolder->setText(output);
					if (!sequenceExport->isEnabled())
						throw QString("native direct sequence control disabled");
					sequenceExport->click();
					if (!lastExport.Active() || lastExport.queueStarted || lastExport.type != "image_sequence")
						throw QString("native direct sequence did not start");
					phase = 2;
					return true;
				}
				output = QDir(directory.path()).filePath(QString("case-%1.mp4").arg(scenario));
				path->setText(output);
				add->click();
				if (scenario == 0)
				{
					secondOutput = QDir(directory.path()).filePath("second-success.mp4");
					path->setText(secondOutput);
					add->click();
				}
				if (!run->isEnabled() || table->rowCount() != (scenario == 0 ? 2 : 1))
					throw QString("queue job did not become pending");
				run->click();
				phase = scenario == 0 ? 3 : 2;
			}
			else if (phase == 2)
			{
				if (!lastExport.Active())
					return true;
				if (table->item(0,3)->text() != "running")
					return true;
				if (scenario == 1)
				{
					if (!cancel->isEnabled())
						return true;
					cancel->click();
				}
				else
				{
					if (QFileInfo::exists(output))
						throw QString("late destination already exists");
					QFile sentinel(output);
					if (!sentinel.open(QIODevice::WriteOnly) || sentinel.write("keep") != 4)
						throw QString("could not create fixture destination");
				}
				phase = 3;
			}
			else if (phase == 3 || phase == 4)
			{
				if (scenario == 0 && QFileInfo::exists(output) && !QFileInfo::exists(secondOutput))
				{
					if (main->renderer != e_renderer_STANDARD || second->renderer != e_renderer_QUICK)
						throw QString("realistic preview restored between queued jobs");
					sawBetween = true;
				}
				if (lastExport.Active() || global::_app->window_state != "")
					return true;
				if (scenario >= 3)
				{
					if (phase == 3)
					{
						phase = 4;
						return true;
					}
					if (lastExport.phase != ExportPhase::Succeeded || table->rowCount())
						throw QString("direct export did not succeed outside queue");
					if (scenario == 3)
					{
						const QImage image(output);
						if (image.isNull() || image.size() != QSize(96,64))
							throw QString("invalid native direct still");
					}
					else
					{
						const QDir frames(output);
						if (frames.entryList(QDir::Files).size() != 30)
							throw QString("invalid native direct sequence");
					}
				}
				else
				{
				if (!clear->isEnabled())
					return true;
				const QString expected = scenario == 0 ? "succeeded" : scenario == 1 ? "cancelled" : "failed";
				if (table->item(0,3)->text() != expected ||
					(scenario == 0 && table->item(1,3)->text() != expected))
					return true;
				if (scenario == 0)
				{
					if (!sawBetween)
						throw QString("queue boundary not observed");
					for (const QString& file : {output,secondOutput})
						if (read(file).mid(4,4) != "ftyp")
							throw QString("bad successful native video");
				}
				else if (scenario == 1)
				{
					if (QFileInfo::exists(output))
						throw QString("cancel published destination");
				}
				else if (read(output) != "keep")
					throw QString("failed destination overwritten");
				}
				if (projection() != viewState || global::_app->timeline_marker.ToReal() != marker ||
					global::_app->timeline_camera.ToInt() != activeCamera ||
					ObjTypeOpt(obj_timeline,cameraId)->selected != selected || global::_app->project_changed ||
					read(project) != source)
					throw QString("export changed projection, camera, selection, marker or source");
				const IntType expectedMain = scenario == 1 ? e_renderer_QUICK : scenario == 4 ? e_renderer_STANDARD : e_renderer_REALISTIC;
				const IntType expectedSecond = scenario == 1 || scenario == 4 ? e_renderer_REALISTIC :
					(scenario == 0 ? e_renderer_QUICK : e_renderer_STANDARD);
				std::fprintf(stderr,"native viewport export restored %d main=%lld second=%lld\n",scenario,
					static_cast<long long>(main->renderer.ToInt()),static_cast<long long>(second->renderer.ToInt()));
				std::fflush(stderr);
				if (main->renderer != expectedMain || second->renderer != expectedSecond)
					throw QString("unexpected native viewport renderer after terminal export");
				if (scenario < 3)
				{
					clear->click();
					if (table->rowCount())
						throw QString("queue not cleared");
				}
				if (++scenario < 5)
					phase = 1;
				else
				{
					std::fprintf(stderr,"native restore viewport preview only after terminal export and preserve user toggle\n");
					std::fflush(stderr);
					phase = -1;
					qApp->exit(0);
				}
			}
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
		return true;
	}

	static bool RunNativeMotionBlurStillTest()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_MOTION_BLUR_STILL_ROOT");
		static QElapsedTimer deadline;
		static int phase = 0;
		static QByteArray source;
		static IntType cameraId = null_, subjectId = null_;
		if (root.isEmpty())
			return false;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto fail = [&](const QString& error) {
			std::fprintf(stderr,"native motion blur direct still failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		if (deadline.elapsed() > 120000)
		{
			fail(QString("timeout phase %1").arg(phase));
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::mc_res == null_ || !World::preview)
			return true;
		const auto* resource = ObjTypeOpt(obj_resource,global::mc_res.ToInt());
		if (!resource || !resource->ready)
			return true;
		ScopeAny scope(global::_app->id);
		const QString project = QDir(root).filePath("direct-still.miproject");
		const QString output = QDir(root).filePath("native-direct-still.png");
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("could not read fixture file");
			return file.readAll();
		};
		try
		{
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				if (QFileInfo::exists(output))
					throw QString("native still destination exists");
				source = read(project);
				if (!project_load(scope,StringType(project),true))
					throw QString("could not open native still fixture");
				phase = 1;
				return true;
			}
			if (phase == 1)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (auto* tl = ObjTypeOpt(obj_timeline,id))
					{
						if (tl->type == e_tl_type_CAMERA && tl->name.ToStr().QStr() == "moving camera")
							cameraId = id;
						if (tl->type == e_tl_type_CUBE && tl->name.ToStr().QStr() == "orange subject")
							subjectId = id;
					}
				if (cameraId == null_ || subjectId == null_)
					throw QString("native still fixture camera or subject missing");
				tl_deselect_all();
				tl_select(ScopeAny(subjectId));
				app_update_tl_edit(scope);
				global::_app->timeline_marker = IntType(10);
				app_update_animate(scope,false,null_,true);
				if (global::_app->timeline_camera != cameraId || global::_app->project_changed)
					throw QString("native still active cut camera not resolved");
				global::_app->project_video_width = IntType(192);
				global::_app->project_video_height = IntType(128);
				global::_app->export_filename = StringType(output);
				static_cast<obj_popup*>(Obj(global::_app->popup_exportimage))->renderer = e_renderer_STANDARD;
				global::render_hidden = false;
				global::render_background = true;
				global::render_watermark = false;
				export_start(scope,StringType("export_image"));
				if (!lastExport.Active() || lastExport.mcpStarted || lastExport.type != "image")
					throw QString("native direct still did not start");
				phase = 2;
				return true;
			}
			if (lastExport.Active() || global::_app->window_state != "")
				return true;
			if (lastExport.phase != ExportPhase::Succeeded || lastExport.frames != 1)
				throw QString("native direct still did not finish");
			const QImage actual(output), expected(QDir(root).filePath("authored-cut-sharp-standard.png"));
			if (actual.isNull() || expected.isNull() || actual.size() != QSize(192,128) ||
				actual.convertToFormat(QImage::Format_RGB888) != expected.convertToFormat(QImage::Format_RGB888))
				throw QString("native direct still blurred across authored camera cut");
			if (global::_app->timeline_marker != IntType(10) || global::_app->timeline_camera != cameraId ||
				!ObjTypeOpt(obj_timeline,subjectId)->selected || global::_app->project_changed || read(project) != source)
				throw QString("native direct still changed authored state");
			std::fprintf(stderr,"native direct still preserves authored active camera cut and exact sharp image\n");
			std::fflush(stderr);
			phase = -1;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			fail(error);
		}
		return true;
	}

	static bool RunNativeRenderQueueDialogTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_RENDER_QUEUE_UI_TEST") == 1;
		static QElapsedTimer deadline;
		static int phase = 0;
		static QString first, second, third, cameraSaveId, projectA, projectB;
		static QByteArray digestA, digestB;
		static IntType cameraInstance = null_;
		if (!enabled)
			return false;
		static QTemporaryDir directory;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto fail = [&](const QString& message)
		{
			std::fprintf(stderr, "native render queue UI failed: %s\n", qPrintable(message));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		if (deadline.elapsed() > 120000)
		{
			fail(QString("timeout in phase %1").arg(phase));
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::mc_res == null_)
			return true;
		obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		if (!App || !App->mainWindow || !App->mcpServer || !directory.isValid())
		{
			fail("missing native window, queue or disposable directory");
			return true;
		}
		ScopeAny scope(global::_app->id);
		auto dialog = []
		{
			for (QWidget* widget : QApplication::topLevelWidgets())
				if (widget->objectName() == "renderQueueDialog")
					return qobject_cast<QDialog*>(widget);
			return static_cast<QDialog*>(nullptr);
		};
		auto projectDigest = [](const QString& path)
		{
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("could not read saved queue UI project");
			return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
		};
		try
		{
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				project_reset(scope);
				const QString folder = QDir(directory.path()).filePath("project");
				if (!QDir().mkpath(folder))
					throw QString("could not create project");
				global::_app->project_name = StringType("queue-ui");
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(QDir(folder).filePath("queue-ui.miproject"));
				const IntType id = new_tl(e_tl_type_CAMERA);
				obj_timeline* camera = ObjTypeOpt(obj_timeline, id);
				if (!camera)
					throw QString("could not create camera");
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				if (!project_save(scope))
					throw QString("could not save project");
				cameraSaveId = camera->save_id.ToStr().QStr();
				cameraInstance = id;
				projectA = QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath();
				digestA = projectDigest(projectA);
				phase = 10;
			}
			else if (phase == 10)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				popup_show(scope, global::_app->popup_exportmovie);
				script_execute(scope, {ID_action_show_render_queue});
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("registered native queue action did not show its dialog");
				auto* add = window->findChild<QPushButton*>("queueAdd");
				auto* run = window->findChild<QPushButton*>("queueRun");
				if (!add || !run || global::_app->popup_current == null_ || add->isEnabled() || run->isEnabled())
					throw QString("queue controls enabled before native popup finished closing");
				phase = 11;
			}
			else if (phase == 11)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("registered native queue dialog disappeared");
				auto* cameras = window->findChild<QComboBox*>("queueCamera");
				auto* output = window->findChild<QLineEdit*>("queueOutput");
				auto* width = window->findChild<QSpinBox*>("queueWidth");
				auto* height = window->findChild<QSpinBox*>("queueHeight");
				auto* fps = window->findChild<QSpinBox*>("queueFps");
				auto* end = window->findChild<QDoubleSpinBox*>("queueEndFrame");
				auto* renderer = window->findChild<QComboBox*>("queueRenderer");
				auto* add = window->findChild<QPushButton*>("queueAdd");
				auto* run = window->findChild<QPushButton*>("queueRun");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				if (!cameras || !output || !width || !height || !fps || !end || !renderer || !add || !run || !table)
					throw QString("native render queue controls missing");
				if (!add->isEnabled())
					return true;
				const int cameraIndex = cameras->findData(cameraSaveId);
				if (cameraIndex < 0)
					throw QString("saved camera missing from queue list");
				cameras->setCurrentIndex(cameraIndex);
				width->setValue(96);
				height->setValue(64);
				fps->setValue(10);
				end->setValue(12);
				renderer->setCurrentIndex(renderer->findData(QString("quick")));
				first = QDir(directory.path()).filePath("first.mp4");
				second = QDir(directory.path()).filePath("second.mp4");
				for (const QString& path : {first, second})
				{
					output->setText(path);
					add->click();
				}
				if (table->rowCount() != 2 || table->item(0, 3)->text() != "pending" ||
					table->item(1, 3)->text() != "pending" || !run->isEnabled())
					throw QString("native queue jobs were not added through controls");
				auto* moveUp = window->findChild<QPushButton*>("queueMoveUp");
				auto* moveDown = window->findChild<QPushButton*>("queueMoveDown");
				if (!moveUp || !moveDown || moveUp->isEnabled() || !moveDown->isEnabled() || table->currentRow() != 0)
					throw QString("native pending reorder controls or bounds missing");
				const QString firstId = table->item(0, 0)->text();
				const QString secondId = table->item(1, 0)->text();
				moveDown->click();
				if (table->item(0, 0)->text() != secondId || table->item(1, 0)->text() != firstId ||
					table->currentRow() != 1 || !moveUp->isEnabled() || moveDown->isEnabled())
					throw QString("native pending move down lost job order or selection");
				moveUp->click();
				if (table->item(0, 0)->text() != firstId || table->item(1, 0)->text() != secondId ||
					table->currentRow() != 0 || moveUp->isEnabled() || !moveDown->isEnabled() ||
					QFileInfo::exists(first) || QFileInfo::exists(second) || projectDigest(projectA) != digestA)
					throw QString("native pending move up changed files or selection");
				std::fprintf(stderr, "native pending queue controls reordered jobs and preserved selected id\n");
				std::fflush(stderr);
				const QString dropped = QDir(directory.path()).filePath("removed-pending.mp4");
				output->setText(dropped);
				add->click();
				auto* remove = window->findChild<QPushButton*>("queueRemove");
				if (!remove || !remove->isEnabled() || table->rowCount() != 3)
					throw QString("native remove record control missing");
				QFile sentinel(dropped);
				if (!sentinel.open(QIODevice::WriteOnly) || sentinel.write("keep output") != 11)
					throw QString("could not write unrelated queue output");
				sentinel.close();
				table->selectRow(2);
				remove->click();
				if (table->rowCount() != 2 || table->item(0, 0)->text() != firstId ||
					table->item(1, 0)->text() != secondId || !sentinel.open(QIODevice::ReadOnly) ||
					sentinel.readAll() != "keep output")
					throw QString("native pending record removal changed unrelated output or jobs");
				sentinel.close();
				auto* openNext = window->findChild<QPushButton*>("queueOpenNextProject");
				if (!openNext || !openNext->isEnabled())
					throw QString("explicit next project control missing");
				openNext->click();
				const auto* existingCamera = ObjTypeOpt(obj_timeline, cameraInstance);
				if (!existingCamera || existingCamera->save_id.ToStr().QStr() != cameraSaveId ||
					table->item(0, 3)->text() != "pending" || table->item(1, 3)->text() != "pending" ||
					QFileInfo::exists(first) || QFileInfo::exists(second) || projectDigest(projectA) != digestA)
					throw QString("opening active queued project changed the scene or started rendering");
				run->click();
				window->close();
				phase = 1;
				std::fprintf(stderr, "native render queue UI added jobs and closed while running\n");
				std::fflush(stderr);
			}
			else if (phase == 1)
			{
				if (!QFileInfo(first).isFile() || !QFileInfo(second).isFile())
					return true;
				for (const QString& path : {first, second})
				{
					QFile file(path);
					if (!file.open(QIODevice::ReadOnly) || file.size() <= 16 || file.read(8).mid(4, 4) != "ftyp")
						throw QString("native queue UI render file invalid");
				}
				script_execute(scope, {ID_action_show_render_queue});
				phase = 2;
			}
			else if (phase == 2)
			{
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("native queue dialog did not reopen");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				auto* clear = window->findChild<QPushButton*>("queueClear");
				if (!table || !clear || table->rowCount() != 2)
					throw QString("native queue dialog lost session jobs");
				if (table->item(0, 3)->text() != "succeeded" || table->item(1, 3)->text() != "succeeded")
					return true;
				if (!clear->isEnabled())
					throw QString("finished queue cannot be cleared");
				auto* remove = window->findChild<QPushButton*>("queueRemove");
				if (!remove || !remove->isEnabled())
					throw QString("finished queue record cannot be removed");
				const auto firstHash = projectDigest(first);
				const auto secondHash = projectDigest(second);
				const QString remainingId = table->item(1, 0)->text();
				table->selectRow(0);
				remove->click();
				if (table->rowCount() != 1 || table->item(0, 0)->text() != remainingId ||
					projectDigest(first) != firstHash || projectDigest(second) != secondHash)
					throw QString("native completed record removal changed output files or other records");
				std::fprintf(stderr, "native remove record control retained pending and completed output files\n");
				std::fflush(stderr);
				clear->click();
				if (table->rowCount() || !QFileInfo(first).isFile() || !QFileInfo(second).isFile())
					throw QString("clearing native queue changed render files");
				if (global::_app->project_changed || projectDigest(projectA) != digestA)
					throw QString("first queue project changed");
				project_reset(scope);
				const QString folder = QDir(directory.path()).filePath("second-project");
				if (!QDir().mkpath(folder))
					throw QString("could not create second queue project");
				global::_app->project_name = StringType("queue-ui-second");
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(QDir(folder).filePath("queue-ui-second.miproject"));
				const IntType id = new_tl(e_tl_type_CAMERA);
				auto* camera = ObjTypeOpt(obj_timeline, id);
				if (!camera)
					throw QString("could not create second project's camera");
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				if (!project_save(scope))
					throw QString("could not save second queue project");
				cameraSaveId = camera->save_id.ToStr().QStr();
				projectB = QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath();
				digestB = projectDigest(projectB);
				third = QDir(directory.path()).filePath("third.mp4");
				phase = 3;
			}
			else if (phase == 3)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("queue dialog lost while switching saved projects");
				auto* cameras = window->findChild<QComboBox*>("queueCamera");
				auto* output = window->findChild<QLineEdit*>("queueOutput");
				auto* width = window->findChild<QSpinBox*>("queueWidth");
				auto* height = window->findChild<QSpinBox*>("queueHeight");
				auto* fps = window->findChild<QSpinBox*>("queueFps");
				auto* end = window->findChild<QDoubleSpinBox*>("queueEndFrame");
				auto* renderer = window->findChild<QComboBox*>("queueRenderer");
				auto* add = window->findChild<QPushButton*>("queueAdd");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				if (!cameras || !output || !width || !height || !fps || !end || !renderer || !add || !table)
					throw QString("second project queue controls missing");
				if (!add->isEnabled() || cameras->findData(cameraSaveId) < 0)
					return true;
				cameras->setCurrentIndex(cameras->findData(cameraSaveId));
				width->setValue(96);
				height->setValue(64);
				fps->setValue(10);
				end->setValue(12);
				renderer->setCurrentIndex(renderer->findData(QString("quick")));
				output->setText(third);
				add->click();
				if (table->rowCount() != 1 || table->item(0, 3)->text() != "pending")
					throw QString("second project job was not added through UI");
				if (!project_load(scope, StringType(projectA)))
					throw QString("could not reopen first project manually");
				phase = 4;
			}
			else if (phase == 4)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("queue dialog lost before explicit open");
				auto* openNext = window->findChild<QPushButton*>("queueOpenNextProject");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				if (!openNext || !table || table->rowCount() != 1)
					throw QString("explicit next project controls missing");
				if (!openNext->isEnabled())
					return true;
				if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != projectA ||
					QFileInfo::exists(third))
					throw QString("queue switched or rendered without explicit action");
				openNext->click();
				if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != projectB ||
					table->item(0, 3)->text() != "pending" || QFileInfo::exists(third) ||
					projectDigest(projectA) != digestA || projectDigest(projectB) != digestB)
					throw QString("explicit next project action did not open matching snapshot without rendering");
				phase = 5;
			}
			else if (phase == 5)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("queue dialog lost after explicit open");
				auto* run = window->findChild<QPushButton*>("queueRun");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				if (!run || !table || table->rowCount() != 1 || table->item(0, 3)->text() != "pending" ||
					QFileInfo::exists(third))
					throw QString("opening the next project auto-started queue");
				if (!run->isEnabled())
					return true;
				run->click();
				phase = 6;
			}
			else if (phase == 6)
			{
				QDialog* window = dialog();
				if (!window || !window->isVisible())
					throw QString("queue dialog lost during second project render");
				auto* table = window->findChild<QTableWidget*>("queueJobs");
				auto* clear = window->findChild<QPushButton*>("queueClear");
				if (!table || !clear || table->rowCount() != 1)
					throw QString("second project queue state missing");
				if (table->item(0, 3)->text() != "succeeded")
					return true;
				QFile video(third);
				if (!video.open(QIODevice::ReadOnly) || video.size() <= 16 || video.read(8).mid(4, 4) != "ftyp" ||
					!QFileInfo(first).isFile() || !QFileInfo(second).isFile() ||
					projectDigest(projectA) != digestA || projectDigest(projectB) != digestB || !clear->isEnabled())
					throw QString("second project video or original project files changed");
				video.close();
				clear->click();
				if (table->rowCount() || !QFileInfo(third).isFile())
					throw QString("clearing next project queue changed render files");
				window->close();
				project_reset(scope);
				std::fprintf(stderr, "native render queue explicit project open and resume verified\n");
				std::fprintf(stderr, "native render queue UI controls, shared autonomous state and files passed\n");
				std::fflush(stderr);
				phase = -1;
				qApp->exit(0);
			}
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
		return true;
	}

	static bool RunNativeProjectBackupOwnershipTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_PROJECT_BACKUP_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto fail = [&](const QString& message)
		{
			std::fprintf(stderr, "native backup ownership failed: %s\n", qPrintable(message));
			std::fflush(stderr);
			done = true;
			qApp->exit(1);
		};
		if (deadline.elapsed() > 120000)
		{
			fail("timeout waiting for native editor");
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::mc_res == null_)
			return true;
		auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready || global::_app->window_state != "")
			return true;
		ScopeAny scope(global::_app->id);
		if (global::_app->popup_current != null_)
		{
			popup_close(scope);
			return true;
		}
		QTemporaryDir directory;
		try
		{
			if (!directory.isValid())
				throw QString("cannot create disposable project directory");
			const QString folder = directory.path();
			const QString a = directory.filePath("scene.a.miproject");
			const QString b = directory.filePath("scene.b.miproject");
			const QString abase = directory.filePath("scene.a");
			const QString bbase = directory.filePath("scene.b");
			const QString legacy = QDir(folder).filePath(QFileInfo(folder).fileName() + ".backup1");
			const QByteArray legacyBytes("unassociated legacy backup");
			QFile old(legacy);
			if (!old.open(QIODevice::WriteOnly) || old.write(legacyBytes) != legacyBytes.size())
				throw QString("cannot create disposable legacy backup");
			old.close();
			auto read = [](const QString& path)
			{
				QFile file(path);
				if (!file.open(QIODevice::ReadOnly))
					throw QString("cannot read " + path);
				return file.readAll();
			};
			auto makeProject = [&](const QString& file, const QString& name)
			{
				project_reset(scope);
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(file);
				global::_app->project_name = StringType(name);
				const IntType id = new_tl(e_tl_type_CAMERA);
				auto* camera = ObjTypeOpt(obj_timeline, id);
				if (!camera)
					throw QString("cannot create backup camera");
				camera->name = StringType(name);
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				if (!project_save(scope))
					throw QString("cannot save original fixture project");
				return read(file);
			};
			auto findCamera = [](const QString& name) -> obj_timeline*
			{
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (auto* tl = ObjTypeOpt(obj_timeline, id); tl && tl->type == e_tl_type_CAMERA &&
						tl->name.ToStr().QStr() == name)
						return tl;
				return nullptr;
			};
			auto backup = [&](const QString& original, const QString& from, const QString& to, const QString& expectedPath)
			{
				if (!project_load(scope, StringType(original)) || global::_app->project_changed)
					throw QString("cannot load original clean project");
				auto* camera = findCamera(from);
				if (!camera)
					throw QString("cannot find original project camera");
				camera->name = StringType(to);
				global::_app->project_changed = true;
				if (!project_backup(scope) || !global::_app->project_changed)
					throw QString("native backup failed or cleared dirty state");
				if (!QFileInfo(expectedPath).isFile())
					throw QString("backup not stored under active project filename");
				return read(expectedPath);
			};
			const QByteArray originalA = makeProject(a, "original A");
			const QByteArray originalB = makeProject(b, "original B");
			const VarType previousAmount = global::_app->setting_backup_amount;
			global::_app->setting_backup_amount = IntType(2);
			const QByteArray a1 = backup(a, "original A", "A backup one", abase + ".backup1");
			const QByteArray b1 = backup(b, "original B", "B backup one", bbase + ".backup1");
			if (read(abase + ".backup1") != a1)
				throw QString("another project overwrote first backup");
			const QByteArray a2 = backup(a, "original A", "A backup two", abase + ".backup1");
			const QByteArray b2 = backup(b, "original B", "B backup two", bbase + ".backup1");
			if (a1 == a2 || b1 == b2 || a2 == b2 || read(abase + ".backup2") != a1 ||
				read(bbase + ".backup2") != b1 || read(abase + ".backup1") != a2 ||
				read(bbase + ".backup1") != b2 || read(legacy) != legacyBytes ||
				read(a) != originalA || read(b) != originalB)
				throw QString("backup rotation or original project bytes changed");
			for (const auto& entry : {qMakePair(a, QString("A backup two")), qMakePair(b, QString("B backup two"))})
			{
				if (!project_load(scope, StringType(entry.first)) || global::_app->project_changed)
					throw QString("cannot open original before recovery");
				action_toolbar_open_last_backup(scope);
				if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() !=
					QFileInfo(entry.first).canonicalFilePath() || !findCamera(entry.second))
					throw QString("open last backup recovered wrong project or filename");
				if (read(a) != originalA || read(b) != originalB || read(legacy) != legacyBytes ||
					read(abase + ".backup1") != a2 || read(abase + ".backup2") != a1 ||
					read(bbase + ".backup1") != b2 || read(bbase + ".backup2") != b1)
					throw QString("opening backup altered authored files");
			}
			const QString moved = directory.filePath("newest-moved.backup");
			if (!QFile::rename(abase + ".backup1", moved) || !project_load(scope, StringType(a)) ||
				global::_app->project_changed || !findCamera("original A"))
				throw QString("cannot prepare sparse backup recovery");
			action_toolbar_open_last_backup(scope);
			if (!findCamera("A backup one") || findCamera("original A") ||
				QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != QFileInfo(a).canonicalFilePath())
				throw QString("open last backup failed to recover surviving second slot");
			if (read(a) != originalA || read(abase + ".backup2") != a1 || read(moved) != a2 ||
				QFileInfo::exists(abase + ".backup1") || read(b) != originalB ||
				read(bbase + ".backup1") != b2 || read(bbase + ".backup2") != b1)
				throw QString("sparse recovery altered authored files");
			std::fprintf(stderr, "native open last backup recovers surviving second slot\n");
			std::fflush(stderr);
			global::_app->setting_backup_amount = previousAmount;
			project_reset(scope);
			std::fprintf(stderr, "native per-project backup ownership rotation and recovery passed\n");
			std::fflush(stderr);
			done = true;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
		return true;
	}

	static bool RunNativeLegacyPackSaveAsTest()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_LEGACY_PACK_FIXTURE");
		if (root.isEmpty())
			return false;
		static QElapsedTimer deadline;
		static int index = 0, step = 0;
		static QByteArray sourceProject;
		if (index < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message)
		{
			if (!condition)
				throw message;
		};
		auto digest = [](const QString& path)
		{
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot open fixture file: ") + path;
			QCryptographicHash hash(QCryptographicHash::Sha256);
			if (!hash.addData(&file) || file.error() != QFile::NoError)
				throw QString("cannot hash fixture file: ") + path;
			return hash.result();
		};
		try
		{
			check(deadline.elapsed() < 180000, QString("native pack Save As timeout at %1/%2").arg(index).arg(step));
			if (!global::_app || load_active() || global::_app->window_state != "" || global::mc_res == null_)
				return true;
			obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready)
				return true;
			const QDir fixture(root);
			QFile namesFile(fixture.filePath("names.txt"));
			check(namesFile.open(QIODevice::ReadOnly), "missing native pack names");
			const QString name = QString::fromUtf8(namesFile.readLine()).trimmed();
			const QString largeName = QString::fromUtf8(namesFile.readLine()).trimmed();
			check(!name.isEmpty() && !largeName.isEmpty(), "missing fixture filenames");
			struct Case { const char* source; const char* target; const char* expected; bool local; bool largeCache; };
			const Case cases[] = {
				{"legacy-local", "local-copy", "expected-local.zip", true, false},
				{"legacy-large", "large-copy", "expected-large.zip", true, false},
				{"large-cache", "large-cache-copy", "expected-large.zip", false, true},
			};
			const Case& item = cases[index];
			const QString filename = item.largeCache ? largeName : name;
			const QString source = fixture.filePath(QString(item.source) + "/scene.miproject");
			const QString target = fixture.filePath(item.target);
			const QString copied = QDir(target).filePath("copy.miproject");
			const QString sourceLocal = QFileInfo(source).dir().filePath(filename);
			const QString targetLocal = QDir(target).filePath(filename);
			const QString expected = fixture.filePath(item.expected);
			const QString shared = QDir(packs_directory_get().QStr()).filePath(name);
			const QString sharedLarge = QDir(packs_directory_get().QStr()).filePath(largeName);
			ScopeAny scope(global::_app->id);
			auto open = [&](const QString& fn)
			{
				check(project_load(scope, StringType(fn), true), "native project open failed: " + fn);
			};
			auto ready = [&](const QString& fn, const QString& pack) -> bool
			{
				if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != QFileInfo(fn).canonicalFilePath())
					return false;
				obj_resource* resource = nullptr;
				for (IntType id : Object::GetAll(ID_obj_resource))
				{
					obj_resource* candidate = ObjTypeOpt(obj_resource, id);
					if (candidate && candidate->type == e_res_type_PACK && candidate->filename.ToStr().QStr() == pack)
						resource = candidate;
				}
				if (!resource || !resource->ready)
					return false;
				bool bound = false;
				for (IntType id : Object::GetAll(ID_obj_timeline))
				{
					obj_timeline* block = ObjTypeOpt(obj_timeline, id);
					if (block && block->type == e_tl_type_BLOCK && !block->has_temp &&
						block->part_of == null_ && block->block_tex == resource->id)
						bound = true;
				}
				check(bound, "native block lost resource pack binding");
				return true;
			};
			auto checkShared = [&]
			{
				check(digest(shared) == digest(fixture.filePath("expected-shared.zip")), "another project's shared pack was changed");
				check(digest(sharedLarge) == digest(fixture.filePath("expected-large.zip")), "large shared pack was changed");
			};
			if (step == 0)
			{
				checkShared();
				sourceProject = digest(source);
				open(source);
				step = 1;
			}
			else if (step == 1 && ready(source, filename))
			{
				check(!QFileInfo::exists(target) && QDir().mkpath(target), "native Save As target must be new");
				check(project_save_as_to(scope, StringType(target), StringType("copy"),
					global::_app->project_author, global::_app->project_description, false), "native nonstrict Save As failed");
				checkShared();
				check(digest(source) == sourceProject, "original project was changed");
				if (item.local)
				{
					check(digest(sourceLocal) == digest(expected), "original local pack was changed");
					check(digest(targetLocal) == digest(expected), "copied local pack differs from source");
				}
				else
					check(!QFileInfo::exists(sourceLocal) && !QFileInfo::exists(targetLocal), "large cached pack unnecessarily copied locally");
				open(copied);
				step = 2;
			}
			else if (step == 2 && ready(copied, filename))
			{
				checkShared();
				if (item.local)
					check(digest(targetLocal) == digest(expected), "reopened native copy lost local pack");
				else
					check(!QFileInfo::exists(targetLocal), "reopened large cached pack unexpectedly local");
				open(fixture.filePath("legacy-cache/scene.miproject"));
				step = 3;
			}
			else if (step == 3 && ready(fixture.filePath("legacy-cache/scene.miproject"), name))
			{
				checkShared();
				std::fprintf(stderr, "native legacy pack Save As verified case %d\n", index);
				std::fflush(stderr);
				step = 0;
				if (++index == 3)
				{
					project_reset(scope);
					std::fprintf(stderr, "native legacy pack Save As and large cache isolation passed\n");
					std::fflush(stderr);
					index = -1;
					qApp->exit(0);
				}
			}
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native legacy pack Save As failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			index = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeImageSequenceUiTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_IMAGE_SEQUENCE_UI_TEST") == 1;
		static QElapsedTimer deadline;
		static int phase = 0;
		static QTemporaryDir directory;
		static QString cameraSaveId, destination, project;
		static QByteArray projectBytes;
		if (!enabled)
			return false;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto fail = [&](const QString& message)
		{
			std::fprintf(stderr, "native PNG sequence UI failed: %s\n", qPrintable(message));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		if (deadline.elapsed() > 120000)
		{
			fail(QString("timeout in phase %1").arg(phase));
			return true;
		}
		if (!global::_app || !Region::loader || load_active() || global::mc_res == null_)
			return true;
		auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
		if (!mcRes || !mcRes->ready)
			return true;
		if (!App || !App->mcpServer || !directory.isValid())
		{
			fail("missing native editor or temporary fixture");
			return true;
		}
		ScopeAny scope(global::_app->id);
		try
		{
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				project_reset(scope);
				const QString folder = directory.filePath("project");
				if (!QDir().mkpath(folder))
					throw QString("cannot create PNG sequence project");
				project = QDir(folder).filePath("sequence.miproject");
				destination = directory.filePath("frames");
				global::_app->project_name = StringType("sequence");
				global::_app->project_file = StringType(project);
				global::_app->project_folder = StringType(folder);
				global::_app->project_tempo = IntType(30);
				const IntType id = new_tl(e_tl_type_CAMERA);
				auto* camera = ObjTypeOpt(obj_timeline, id);
				if (!camera)
					throw QString("cannot create PNG sequence camera");
				cameraSaveId = camera->save_id.ToStr().QStr();
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				global::_app->timeline_marker = IntType(7);
				if (!project_save(scope))
					throw QString("cannot save PNG sequence project");
				QFile source(project);
				if (!source.open(QIODevice::ReadOnly))
					throw QString("cannot read original PNG sequence project");
				projectBytes = source.readAll();
				script_execute(scope, {ID_action_show_render_queue});
				phase = 1;
			}
			else if (phase == 1)
			{
				if (global::_app->window_state != "" || global::_app->popup_current != null_)
					return true;
				QDialog* dialog = nullptr;
				for (auto* widget : QApplication::topLevelWidgets())
					if (widget->objectName() == "renderQueueDialog")
						dialog = qobject_cast<QDialog*>(widget);
				if (!dialog || !dialog->isVisible())
					throw QString("native PNG sequence controls are not visible");
				auto* cameras = dialog->findChild<QComboBox*>("queueCamera");
				auto* width = dialog->findChild<QSpinBox*>("queueWidth");
				auto* height = dialog->findChild<QSpinBox*>("queueHeight");
				auto* fps = dialog->findChild<QSpinBox*>("queueFps");
				auto* start = dialog->findChild<QDoubleSpinBox*>("queueStartFrame");
				auto* end = dialog->findChild<QDoubleSpinBox*>("queueEndFrame");
				auto* renderer = dialog->findChild<QComboBox*>("queueRenderer");
				auto* samples = dialog->findChild<QSpinBox*>("queueSamples");
				auto* folder = dialog->findChild<QLineEdit*>("sequenceFolder");
				auto* alpha = dialog->findChild<QCheckBox*>("sequenceAlpha");
				auto* compression = dialog->findChild<QSpinBox*>("sequenceCompression");
				auto* run = dialog->findChild<QPushButton*>("sequenceExport");
				if (!cameras || !width || !height || !fps || !start || !end || !renderer || !samples || !folder || !alpha || !compression || !run)
					throw QString("native PNG sequence controls missing");
				if (samples->value() != 0)
					throw QString("native quality override is not default project quality");
				if (compression->value() != -1 || compression->minimum() != -1 || compression->maximum() != 9)
					throw QString("native PNG compression is not default or has wrong bounds");
				if (!run->isEnabled())
					return true;
				const int cameraIndex = cameras->findData(cameraSaveId);
				if (cameraIndex < 0)
					throw QString("PNG sequence camera missing");
				cameras->setCurrentIndex(cameraIndex);
				width->setValue(97);
				height->setValue(65);
				fps->setValue(30);
				start->setValue(2);
				end->setValue(5);
				renderer->setCurrentIndex(renderer->findData(QString("quick")));
				if (samples->isEnabled())
					throw QString("sample override enabled for Quick renderer");
				renderer->setCurrentIndex(renderer->findData(QString("realistic")));
				if (!samples->isEnabled())
					throw QString("sample override disabled for Realistic renderer");
				samples->setValue(2);
				compression->setValue(0);
				folder->setText(destination);
				alpha->setChecked(true);
				run->click();
				if (!lastExport.Active() || lastExport.type != "image_sequence" || lastExport.total != 3 || lastExport.sampleOverride != 2 || lastExport.pngCompression != 0)
					throw QString("native PNG sequence did not start exact frame interval and quality");
				phase = 2;
			}
			else if (phase == 2)
			{
				if (lastExport.Active() || global::_app->window_state == "export_movie")
					return true;
				const QDir output(destination);
				if (lastExport.phase != ExportPhase::Succeeded || lastExport.frames != 3 ||
					lastExport.completedSamples != 6 || lastExport.lastFrameSamples != 2 || lastExport.pngCompression != 0 ||
					output.entryList(QDir::Files, QDir::Name) != QStringList{"frame_1.png", "frame_2.png", "frame_3.png"} ||
					!output.entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty())
					throw QString("native PNG sequence output count or status differs");
				for (const QString& name : output.entryList(QDir::Files))
				{
					const QImage image(output.filePath(name));
					if (image.isNull() || image.width() != 97 || image.height() != 65 || !image.hasAlphaChannel())
						throw QString("PNG sequence dimensions or alpha differ");
				}
				QFile source(project);
				if (!source.open(QIODevice::ReadOnly) || source.readAll() != projectBytes ||
					global::_app->project_changed || global::_app->timeline_marker.ToReal() != 7)
					throw QString("PNG sequence changed authored project or marker");
				source.close();
				project_reset(scope);
				std::fprintf(stderr, "native per-export quality controls and completed samples passed\n");
				std::fprintf(stderr, "native PNG compression control and output passed\n");
				std::fprintf(stderr, "native PNG sequence controls, exact frame interval and authored state passed\n");
				std::fflush(stderr);
				phase = -1;
				qApp->exit(0);
			}
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
		return true;
	}


	static void CheckNativeSoundResize(ScopeAny appScope, IntType source)
	{
		struct Key
		{
			IntType id;
			RealType frame;
			QVector<VarType> values;
		};
		const IntType a = new_tl(e_tl_type_AUDIO_TRACK);
		const IntType b = new_tl(e_tl_type_AUDIO_TRACK);
		auto* ta = ObjTypeOpt(obj_timeline, a);
		auto* tb = ObjTypeOpt(obj_timeline, b);
		if (!ta || !tb)
			throw QString("native audio resize fixture track creation failed");
		ta->animated = tb->animated = true;
		auto create = [&](IntType tl, const QVector<IntType>& frames) {
			QVector<Key> result;
			for (int i = 0; i < frames.size(); ++i)
			{
				const IntType id = tl_keyframe_add(ScopeAny(tl), frames[i]);
				auto* key = ObjTypeOpt(obj_keyframe, id);
				key->value[e_value_SOUND_OBJ] = source;
				key->value[e_value_SOUND_START] = RealType(.125 + .0625 * i);
				key->value[e_value_SOUND_END] = RealType(.25);
				key->value[e_value_SOUND_VOLUME] = RealType(.125 * (i + 1));
				key->value[e_value_SOUND_PITCH] = RealType(1 + .125 * i);
				Key record{id, key->position.ToReal(), {}};
				for (IntType v = 0; v < e_value_amount; ++v)
					record.values.append(tl_value_get_save_id(v, key->value.Value(v)));
				result.append(record);
			}
			return result;
		};
		const QVector<Key> originalA = create(a, {0, 3, 4, 8, 12});
		const QVector<Key> originalB = create(b, {0, 2, 6});
		tl_update_list(appScope);
		tl_update_values(ScopeAny(a));
		tl_update_values(ScopeAny(b));
		tl_update_matrix(appScope);
		app_update_tl_edit(appScope);
		project_update_counts();
		auto verifyTrack = [&](obj_timeline* track, const QVector<Key>& expected, const char* phase) {
			List* list = FindList(track->keyframe_list);
			if (!list || list->vec.size() != expected.size())
			{
				for (const Key& key : expected)
					if (ObjTypeOpt(obj_keyframe, key.id) && ds_list_find_index(track->keyframe_list, key.id) < 0)
						tl_keyframe_add(ScopeAny(track->id), key.frame, key.id);
				throw QString("%1: native audio resize lost keys (expected %2)").arg(phase).arg(expected.size());
			}
			for (int n = 0; n < expected.size(); ++n)
			{
				const Key& want = expected[n];
				const IntType id = list->vec[n].value.ToInt();
				auto* key = ObjTypeOpt(obj_keyframe, id);
				if (!key || id != want.id || key->position.ToReal() != want.frame)
					throw QString("%1: audio resize native key identity or position mismatch at %2").arg(phase).arg(n);
				for (IntType v = 0; v < e_value_amount; ++v)
					if (tl_value_get_save_id(v, key->value.Value(v)) != want.values[v])
						throw QString("%1: audio resize key %2 value %3 differs").arg(phase).arg(n).arg(qint64(v));
			}
		};
		auto verify = [&](const QVector<Key>& expected, const char* phase) {
			verifyTrack(ta, expected, phase);
			verifyTrack(tb, originalB, phase);
		};
		auto selection = [&](bool choose, bool keyframe) {
			tl_deselect_all();
			if (choose && keyframe)
				tl_keyframe_select(originalB[1].id);
			else if (choose)
				tl_select(ScopeAny(b));
			app_update_tl_edit(appScope);
		};
		auto checkSelection = [&](bool choose, bool keyframe) {
			if (ta->selected || bool(tb->selected) != choose)
				throw QString("native audio resize replay changed timeline selection");
			for (const Key& key : originalA)
				if (ObjTypeOpt(obj_keyframe, key.id)->selected)
					throw QString("native audio resize replay selected target key");
			for (const Key& key : originalB)
				if (bool(ObjTypeOpt(obj_keyframe, key.id)->selected) != (keyframe && key.id == originalB[1].id))
					throw QString("native audio resize replay changed unrelated selection");
		};
		auto resize = [&](IntType delta, bool both, const QVector<IntType>& order, const QVector<IntType>& frames) {
			QVector<Key> changed;
			for (int n = 0; n < order.size(); ++n)
			{
				Key k = originalA[order[n]];
				k.frame = frames[n];
				if (order[n] == 2 || (both && order[n] == 3))
					k.values[e_value_SOUND_START] = k.values[e_value_SOUND_START].ToReal() +
						RealType(delta) / global::_app->project_tempo.ToReal();
				changed.append(k);
			}
			tl_deselect_all();
			tl_keyframe_select(originalA[2].id);
			if (both)
				tl_keyframe_select(originalA[3].id);
			app_update_tl_edit(appScope);
			global::_app->timeline_mouse_pos = IntType(4);
			action_tl_keyframes_sound_resize_start(appScope);
			global::_app->timeline_mouse_pos = IntType(4) + delta;
			action_tl_keyframes_sound_resize(appScope);
			action_tl_keyframes_sound_resize_done(appScope);
			verify(changed, "native resize");
			selection(true, false);
			action_toolbar_undo(appScope);
			verify(originalA, "resize undo with unrelated timeline selected");
			checkSelection(true, false);
			selection(true, true);
			action_toolbar_redo(appScope);
			verify(changed, "resize redo with unrelated key selected");
			checkSelection(true, true);
			selection(false, false);
			action_toolbar_undo(appScope);
			verify(originalA, "resize repeated undo after deselection");
			checkSelection(false, false);
			action_toolbar_redo(appScope);
			verify(changed, "resize repeated redo after deselection");
			action_toolbar_undo(appScope);
			verify(originalA, "resize restored for next case");
		};
		verify(originalA, "initial resize fixture");
		resize(2, true, {0,1,2,3,4}, {0,3,6,10,12});
		resize(4, true, {0,1,2,4,3}, {0,3,8,12,13});
		resize(-1, false, {0,1,2,3,4}, {0,3,4,8,12});
		std::fprintf(stderr, "native audio left resize undo redo, collision, trim-only and unrelated selection verified\n");
		std::fflush(stderr);
	}

	static bool RunNativeAudioPreviewPhaseTest()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_AUDIO_PREVIEW_FIXTURE");
		if (root.isEmpty())
			return false;
		static QElapsedTimer deadline;
		static int phase = 0;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message)
		{
			if (!condition)
				throw message;
		};
		try
		{
			check(deadline.elapsed() < 120000, "native audio preview fixture timed out");
			if (!global::_app || load_active() || global::_app->window_state != "" || global::mc_res == null_)
				return true;
			obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready)
				return true;
			ScopeAny scope(global::_app->id);
			const QString project = QDir(root).filePath("project/audio-preview.miproject");
			if (phase == 0)
			{
				check(project_load(scope, StringType(project), true), "native audio preview project open failed");
				phase = 1;
				return true;
			}
			if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != QFileInfo(project).canonicalFilePath())
				return true;
			obj_timeline* track = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
			{
				obj_timeline* candidate = ObjTypeOpt(obj_timeline, id);
				if (candidate && candidate->type == e_tl_type_AUDIO_TRACK && candidate->name == StringType("preview-phase-track"))
					track = candidate;
			}
			if (!track)
				return true;
			obj_keyframe* first = nullptr;
			obj_keyframe* second = nullptr;
			for (IntType id : Object::GetAll(ID_obj_keyframe))
			{
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
				if (key && key->timeline == track->id && key->position == IntType(5))
					first = key;
				if (key && key->timeline == track->id && key->position == IntType(6))
					second = key;
			}
			check(first && second, "expected two audio clips");
			obj_resource* resource = ObjTypeOpt(obj_resource, first->value.Value(e_value_SOUND_OBJ).ToInt());
			if (!resource || !resource->ready)
				return true;
			check(resource->sound_samples == 35280 && first->value.Value(e_value_SOUND_PITCH) == RealType(2) &&
				second->value.Value(e_value_SOUND_OBJ) == resource->id, "unexpected decoded fixture");
			check(App->audio.supported, "native test requires the OpenAL null output backend");
			const double tempo = global::_app->project_tempo.ToReal();
			auto reference = [&](obj_keyframe* key, double marker) {
				const int64_t start = std::llround(key->value.Value(e_value_SOUND_START).ToReal() * 44100);
				const int64_t elapsed = std::llround((marker - key->position.ToReal()) / tempo * 44100);
				const double phase = double(start + elapsed) * key->value.Value(e_value_SOUND_PITCH).ToReal();
				return double(static_cast<int64_t>(phase) % 35280) / 44100;
			};
			auto checkInstance = [&](obj_keyframe* key, double marker) {
				SoundInstance* instance = FindSoundInstance(key->sound_play_index);
				check(instance && instance->alSource, "native OpenAL sound instance was not started");
				check(std::abs(instance->position - reference(key, marker)) < 1e-12 &&
					instance->pitch == key->value.Value(e_value_SOUND_PITCH).ToReal() &&
					instance->gain == key->value.Value(e_value_SOUND_VOLUME).ToReal() &&
					instance->loop == (key->value.Value(e_value_SOUND_END) > IntType(0)),
					QString("wrong native source phase for frame %1 at marker %2").arg(key->position.ToReal()).arg(marker));
			};

			global::_app->timeline_marker = IntType(5);
			action_tl_play_start(scope);
			checkInstance(first, 5);
			check(!FindSoundInstance(second->sound_play_index), "future clip started early");

			global::_app->timeline_marker = IntType(8);
			action_tl_play_start(scope);
			checkInstance(first, 8);
			checkInstance(second, 8);
			tl_audio_stop();

			global::_app->timeline_marker_previous = IntType(4);
			global::_app->timeline_marker = IntType(8);
			global::_app->timeline_playing = true;
			tl_update_values(ScopeAny(track->id));
			checkInstance(first, 8);
			checkInstance(second, 8);
			global::_app->timeline_marker_previous = IntType(8);
			global::_app->timeline_marker = first->position.ToReal() + tl_keyframe_length(first->id);
			tl_update_values(ScopeAny(track->id));
			check(!FindSoundInstance(first->sound_play_index) && !FindSoundInstance(second->sound_play_index),
				"audio clip remained active at exclusive end");
			global::_app->timeline_playing = false;
			tl_audio_stop();

			tl_audio_scrub_end(scope, true);
			tl_audio_scrub(scope, IntType(8));
			tl_audio_scrub(scope, IntType(7));
			const VarType burst = global::_app->timeline_scrub_sounds.Value(IntType(global::_app->timeline_scrub_burst_index));
			check(burst.Arr().Size() == 2, "reverse scrub did not start both overlapping clips");
			for (IntType i = 0; i < burst.Arr().Size(); ++i)
			{
				SoundInstance* instance = FindSoundInstance(burst.Value(i).Value(0).ToInt());
				check(instance && instance->alSource, "reverse scrub lost native audio instance");
				obj_keyframe* key = instance->pitch == 2.0 ? first : second;
				const double offset = std::clamp(reference(key, 7) - 0.096 * instance->pitch, 0.0, 0.8 - 0.001);
				check(std::abs(instance->position - offset) < 1e-12 && instance->gain == 0,
					"reverse scrub envelope or offset changed");
			}
			tl_audio_scrub_end(scope, true);
			CheckNativeSoundResize(scope, resource->id);
			project_reset(scope);
			std::fprintf(stderr, "native preview audio seek, skipped markers, exclusive end and reverse scrub passed\n");
			std::fflush(stderr);
			phase = -1;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native audio preview phase failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeReactiveResourceHistoryTest()
	{
		static const QString fixture = qEnvironmentVariable("MINEIMATOR_NATIVE_REACTIVE_FIXTURE");
		if (fixture.isEmpty())
			return false;
		static QElapsedTimer deadline;
		static IntType phase = 0;
		static VarType sourceSaveId;
		static RealType originalZ = 0;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message)
		{
			if (!condition)
				throw message;
		};
		try
		{
			check(deadline.elapsed() < 120000, "audio reactive resource history timed out");
			if (!global::_app || load_active() || global::_app->window_state != "" || global::mc_res == null_)
				return true;
			obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready)
				return true;
			const QString project = QDir(fixture).filePath("audio-reactive.miproject");
			ScopeAny scope(global::_app->id);
			if (phase == 0)
			{
				check(project_load(scope, StringType(project), true), "reactive fixture project did not open");
				phase = 1;
				return true;
			}
			if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != QFileInfo(project).canonicalFilePath())
				return true;
			obj_timeline* cube = nullptr;
			obj_timeline* switchCube = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
			{
				obj_timeline* timeline = ObjTypeOpt(obj_timeline, id);
				if (timeline && timeline->name == StringType("direct-reactive-cube"))
					cube = timeline;
				if (timeline && timeline->name == StringType("switch-reactive-cube"))
					switchCube = timeline;
			}
			if (!cube || !switchCube)
				return true;
			auto modifier = [](obj_timeline* owner) -> obj_timeline* {
				for (IntType id : Object::GetAll(ID_obj_timeline))
				{
					obj_timeline* candidate = ObjTypeOpt(obj_timeline, id);
					if (candidate && candidate->parent == owner->id && candidate->type == e_tl_type_MODIFIER &&
						candidate->modifier_type == e_modifier_AUDIO_REACTIVE)
						return candidate;
				}
				return nullptr;
			};
			obj_timeline* direct = modifier(cube);
			obj_timeline* switched = modifier(switchCube);
			check(direct && switched, "reactive modifier missing");
			obj_keyframe* switchedKey = nullptr;
			for (IntType id : Object::GetAll(ID_obj_keyframe))
			{
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, id);
				if (key && key->timeline == switched->id && key->position == IntType(10))
					switchedKey = key;
			}
			check(switchedKey, "animated direct source binding missing");
			obj_resource* sound = ObjTypeOpt(obj_resource, direct->value.Value(e_value_MODIFIER_AUDIO_SOURCE).ToInt());
			if (phase == 1)
			{
				if (!sound || !sound->ready)
					return true;
				check(sound->type == e_res_type_SOUND && switchedKey->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == sound->id,
					"wrong direct sound source binding");
				sourceSaveId = sound->save_id;
				tl_deselect_all();
				tl_select(ScopeAny(direct->id));
				app_update_tl_edit(scope);
				if (direct->animated)
				{
					check(ds_list_size(direct->keyframe_list) <= 1, "direct source cannot become nonanimated");
					action_tl_animated(scope, false);
				}
				check(!direct->animated && ds_list_size(direct->keyframe_list) == 0 &&
					direct->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == sound->id,
					"native unanimated direct source conversion failed");
				check(project_save(scope), "native static audio source save failed");
				check(project_load(scope, StringType(project), true), "native static audio source reopen failed");
				phase = 2;
				return true;
			}
			else if (phase == 2)
			{
				if (!sound || !sound->ready)
					return true;
				check(!direct->animated && sound->save_id == sourceSaveId &&
					switchedKey->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == sound->id,
					"static and keyed durable sources did not reopen");
				global::_app->timeline_marker = IntType(5);
				app_update_animate(scope, false, null_, true);
				originalZ = cube->world_pos.Value(Z_).ToReal();
				check(originalZ > 0, "reactive direct matrix did not move");
				project_update_counts();
				check(sound->count > 0, "referenced direct audio was reported unused");
				history_clear(scope);
				global::res_edit = sound->id;
				action_res_remove(scope);
				check(save_id_find(sourceSaveId) == null_ && direct->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_ &&
					switchedKey->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_, "resource deletion left stale audio references");
				app_update_animate(scope, false, null_, true);
				check(std::abs(cube->world_pos.Value(Z_).ToReal()) < 1e-6, "deleted direct source still moves matrix");
				action_toolbar_undo(scope);
				phase = 3;
			}
			else if (phase == 3)
			{
				const VarType restored = save_id_find(sourceSaveId);
				obj_resource* replacement = restored == null_ ? nullptr : ObjTypeOpt(obj_resource, restored.ToInt());
				if (!replacement || !replacement->ready)
					return true;
				check(direct->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == restored &&
					switchedKey->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == restored, "sound undo failed to restore static and keyed refs");
				app_update_animate(scope, false, null_, true);
				check(std::abs(cube->world_pos.Value(Z_).ToReal() - originalZ) < 2e-5, "sound undo changed direct matrix");
				action_toolbar_redo(scope);
				check(save_id_find(sourceSaveId) == null_ && direct->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_ &&
					switchedKey->value.Value(e_value_MODIFIER_AUDIO_SOURCE) == null_, "sound redo left stale references");
				app_update_animate(scope, false, null_, true);
				check(std::abs(cube->world_pos.Value(Z_).ToReal()) < 1e-6, "sound redo left matrix displacement");
				project_reset(scope);
				std::fprintf(stderr, "native reactive sound resource removal, undo/redo, static and keyed refs passed\n");
				std::fflush(stderr);
				phase = -1;
				qApp->exit(0);
			}
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native reactive resource history failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeMovieHiddenAudioTest()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_MOVIE_HIDDEN_AUDIO_FIXTURE");
		if (root.isEmpty())
			return false;
		static QElapsedTimer deadline;
		static int phase = 0;
		static QByteArray original;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message) {
			if (!condition)
				throw message;
		};
		try
		{
			check(deadline.elapsed() < 120000, "native movie hidden audio timed out");
			if (!global::_app || load_active() || global::mc_res == null_)
				return true;
			obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready || lastExport.Active())
				return true;
			ScopeAny scope(global::_app->id);
			const QString project = QDir(root).filePath("project/audio-hidden.miproject");
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				QFile file(project);
				check(file.open(QIODevice::ReadOnly), "cannot read audio fixture");
				original = file.readAll();
				check(project_load(scope, StringType(project), true), "audio fixture project did not open");
				phase = 1;
				return true;
			}
			if (QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() != QFileInfo(project).canonicalFilePath())
				return true;
			if (global::_app->window_state != "")
				return true;
			if (phase == 1)
			{
				int ready = 0;
				for (IntType id : Object::GetAll(ID_obj_resource))
				{
					obj_resource* res = ObjTypeOpt(obj_resource, id);
					if (res && res->type == e_res_type_SOUND && res->ready && res->sound_samples == 44100)
						++ready;
				}
				if (ready != 1)
					return true;
				int visible = 0, hidden = 0;
				for (IntType id : Object::GetAll(ID_obj_timeline))
				{
					obj_timeline* track = ObjTypeOpt(obj_timeline, id);
					if (track && track->type == e_tl_type_AUDIO_TRACK)
						track->hide ? ++hidden : ++visible;
				}
				check(visible == 1 && hidden == 1, "expected visible and hidden audio tracks");
				global::_app->project_video_width = IntType(64);
				global::_app->project_video_height = IntType(64);
				global::_app->timeline_region_start = IntType(0);
				global::_app->timeline_region_end = IntType(20);
				global::_app->timeline_marker = IntType(7);
				action_toolbar_export_movie(scope);
				phase = 2;
				return true;
			}
			if (phase == 2 || phase == 4)
			{
				obj_popup* popup = ObjTypeOpt(obj_popup, global::_app->popup_exportmovie);
				if (!popup || global::_app->popup_current != popup->id)
					return true;
				const bool include = phase == 4;
				action_toolbar_exportmovie_format(scope, StringType("mp4"));
				action_toolbar_exportmovie_frame_rate(scope, IntType(20));
				action_toolbar_export_renderer(scope, e_renderer_STANDARD);
				if (bool(popup->include_audio) != true)
					action_toolbar_exportmovie_include_audio(scope);
				if (bool(popup->include_hidden) != include)
					action_toolbar_export_include_hidden(scope);
				check(bool(popup->include_hidden) == include && bool(popup->include_audio), "native movie popup toggles failed");
				const auto marker = global::_app->timeline_marker;
				const auto history = global::_app->history_amount;
				const auto changed = global::_app->project_changed;
				const auto range = ReadNativeMovieRange(popup->framespersecond.ToReal());
				check(range.selected && range.start == 0 && range.end == 20 && range.fps == 20 && range.frames == 20,
					"native movie selected range summary differs");
				action_toolbar_exportmovie_frame_rate(scope, IntType(30));
				const auto faster = ReadNativeMovieRange(popup->framespersecond.ToReal());
				check(faster.selected && faster.start == 0 && faster.end == 20 && faster.fps == 30 && faster.frames == 30,
					"native movie range did not follow output fps");
				action_toolbar_exportmovie_frame_rate(scope, IntType(20));
				const auto regionStart = global::_app->timeline_region_start;
				const auto regionEnd = global::_app->timeline_region_end;
				global::_app->timeline_region_start = null_;
				global::_app->timeline_region_end = null_;
				const auto full = ReadNativeMovieRange(popup->framespersecond.ToReal());
				check(!full.selected && full.start == 0 && full.end == global::_app->timeline_length.ToReal() &&
					full.frames == std::max(1.0, std::ceil(full.end)), "native full timeline range differs");
				global::_app->timeline_region_start = regionStart;
				global::_app->timeline_region_end = regionEnd;
				check(global::_app->timeline_marker == marker && global::_app->history_amount == history &&
					global::_app->project_changed == changed && !lastExport.Active(), "native range summary mutated editor");
				global::render_hidden = !include;
				const QString path = QDir(root).filePath(include ? "included.mp4" : "excluded.mp4");
				check(!QFileInfo::exists(path), "native output already exists");
				StartNativeMovieExport(scope, StringType(path));
				check(lastExport.Active() && lastExport.total == range.frames && bool(global::render_hidden) == include,
					"native movie export did not start with chosen visibility and interval");
				phase++;
				return true;
			}
			check(lastExport.phase == ExportPhase::Succeeded && lastExport.frames == 20 &&
				global::_app->timeline_marker == IntType(7), "native movie failed or marker changed");
			if (phase == 3)
			{
				action_toolbar_export_movie(scope);
				phase = 4;
				return true;
			}
			QFile file(project);
			check(file.open(QIODevice::ReadOnly) && file.readAll() == original, "native movie changed authored project bytes");
			check(QFileInfo(QDir(root).filePath("excluded.mp4")).size() > 0 &&
				QFileInfo(QDir(root).filePath("included.mp4")).size() > 0, "missing native movie outputs");
			project_reset(scope);
			std::fprintf(stderr, "native GUI movie hidden audio toggle and authored project passed\n");
			std::fprintf(stderr, "native movie popup range summary follows selected and full timeline, output fps and actual export\n");
			std::fflush(stderr);
			phase = -1;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native GUI movie hidden audio failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeLegacyPngCollisionTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_LEGACY_PNG_COLLISION_TEST") == 1;
		static QElapsedTimer deadline;
		static int phase = 0;
		static QTemporaryDir directory;
		static QString project, prefix;
		static QByteArray projectBytes, occupiedBytes;
		static QTimer dismiss;
		static bool expectedDialogSeen = false;
		if (!enabled)
			return false;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message) {
			if (!condition)
				throw message;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read native PNG fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 120000, "native legacy PNG collision timed out");
			if (!global::_app || load_active() || global::mc_res == null_)
				return true;
			auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready || lastExport.Active())
				return true;
			ScopeAny scope(global::_app->id);
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				check(directory.isValid(), "cannot create native PNG fixture directory");
				project_reset(scope);
				const QString folder = directory.filePath("project");
				check(QDir().mkpath(folder), "cannot create native PNG fixture project");
				project = QDir(folder).filePath("scene.miproject");
				prefix = directory.filePath("legacy");
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(project);
				global::_app->project_name = StringType("legacy PNG");
				global::_app->project_video_width = IntType(64);
				global::_app->project_video_height = IntType(66);
				global::_app->project_tempo = IntType(30);
				const IntType camera = new_tl(e_tl_type_CAMERA);
				check(ObjTypeOpt(obj_timeline, camera) != nullptr, "cannot create native PNG camera");
				tl_keyframe_add(ScopeAny(camera), IntType(3));
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				global::_app->timeline_region_start = IntType(0);
				global::_app->timeline_region_end = IntType(3);
				global::_app->timeline_marker = IntType(1);
				check(project_save(scope), "cannot save native PNG project");
				projectBytes = read(project);
				QImage occupied(64, 66, QImage::Format_RGBA8888);
				occupied.fill(QColor(251, 14, 173, 255));
				check(occupied.save(prefix + "_2.png"), "cannot write existing numbered PNG");
				occupiedBytes = read(prefix + "_2.png");
				check(!QFileInfo::exists(prefix + ".png") && !QFileInfo::exists(prefix + "_1.png") &&
					!QFileInfo::exists(prefix + "_3.png"), "unexpected original fixture output");
				action_toolbar_export_movie(scope);
				phase = 1;
				return true;
			}
			if (phase == 1)
			{
				auto* popup = ObjTypeOpt(obj_popup, global::_app->popup_exportmovie);
				if (!popup || global::_app->popup_current != popup->id)
					return true;
				action_toolbar_exportmovie_format(scope, StringType("png"));
				action_toolbar_exportmovie_frame_rate(scope, IntType(30));
				action_toolbar_export_renderer(scope, e_renderer_STANDARD);
				const auto range = ReadNativeMovieRange(popup->framespersecond.ToReal());
				check(range.selected && range.start == 0 && range.end == 3 && range.frames == 3,
					"legacy PNG fixture range differs");
				const QString expectedText = text_get({StringType("error/export_movie")}).ToStr().QStr();
				const QString expectedTitle = text_get({StringType("error/export_movie_caption")}).ToStr().QStr();
				QObject::connect(&dismiss, &QTimer::timeout, [expectedText, expectedTitle]() {
					auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
					if (!box)
						return;
					const bool expected = phase == 2 && lastExport.phase == ExportPhase::Failed &&
						lastExport.frames == 1 && lastExport.error.find("unavailable or occupied") != std::string::npos &&
						box->text() == expectedText && box->windowTitle() == expectedTitle;
					dismiss.stop();
					if (!expected)
					{
						std::fprintf(stderr, "unexpected native legacy PNG dialog: %s / %s; state=%s frames=%llu\n",
							qPrintable(box->windowTitle()), qPrintable(box->text()), lastExport.State(),
							static_cast<unsigned long long>(lastExport.frames));
						std::fflush(stderr);
						phase = -1;
						qApp->exit(1);
						return;
					}
					expectedDialogSeen = true;
					std::fprintf(stderr, "native legacy PNG expected collision error dialog observed and acknowledged\n");
					std::fflush(stderr);
					box->accept();
				});
				dismiss.start(20);
				std::fprintf(stderr, "native legacy PNG collision fixture starting actual export\n");
				std::fflush(stderr);
				StartNativeMovieExport(scope, StringType(prefix + ".png"));
				check(lastExport.Active() && !lastExport.mcpStarted && lastExport.type == "image_sequence" &&
					lastExport.total == 3, "legacy PNG path did not start");
				phase = 2;
				return true;
			}
			check(global::_app->window_state != "export_movie", "native PNG export failed to leave movie state");
			const QImage first(prefix + "_1.png");
			check(!first.isNull() && first.width() == 64 && first.height() == 66, "native PNG first output missing");
			check(read(project) == projectBytes && !global::_app->project_changed &&
				global::_app->timeline_marker == IntType(1), "native PNG export altered original project or marker");
			dismiss.stop();
			check(expectedDialogSeen && lastExport.phase == ExportPhase::Failed && lastExport.frames == 1 &&
				lastExport.error.find("unavailable or occupied") != std::string::npos,
				"legacy PNG did not show expected failure on occupied numbered file");
			check(read(prefix + "_2.png") == occupiedBytes && !QFileInfo::exists(prefix + "_3.png"),
				"legacy PNG modified occupied file or continued after collision");
			check(QDir(directory.path()).entryList(QStringList{"*.png"}, QDir::Files, QDir::Name) ==
				QStringList{"legacy_1.png", "legacy_2.png"}, "legacy PNG unexpected output set");
			std::fprintf(stderr, "native legacy PNG sequence rejects occupied numbered frame without overwrite\n");
			const QByteArray hash = QCryptographicHash::hash(read(prefix + "_1.png"), QCryptographicHash::Sha256).toHex();
			std::fprintf(stderr, "native legacy PNG first frame SHA256 %s\n", hash.constData());
			std::fflush(stderr);
			phase = -1;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native legacy PNG collision failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeLegacyPngToastTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_LEGACY_PNG_TOAST_TEST") == 1;
		static QElapsedTimer deadline;
		static int phase = 0, frames = 3;
		static QTemporaryDir directory;
		static QString project, prefix;
		static QByteArray projectBytes;
		if (!enabled)
			return false;
		if (phase < 0)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& message) {
			if (!condition)
				throw message;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read native PNG fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 120000, "native legacy PNG toast timed out");
			if (!global::_app || load_active() || global::mc_res == null_)
				return true;
			auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready || lastExport.Active())
				return true;
			ScopeAny scope(global::_app->id);
			auto prepare = [&]() {
				prefix = directory.filePath(frames == 3 ? "legacy-short" : "legacy-padded");
				global::_app->timeline_region_start = IntType(0);
				global::_app->timeline_region_end = IntType(frames);
				global::_app->timeline_marker = IntType(1);
				check(project_save(scope), "cannot save native PNG toast project");
				projectBytes = read(project);
				action_toolbar_export_movie(scope);
				phase = 1;
			};
			if (phase == 0)
			{
				if (global::_app->window_state != "")
					return true;
				if (global::_app->popup_current != null_)
				{
					popup_close(scope);
					return true;
				}
				check(directory.isValid(), "cannot create native PNG toast directory");
				project_reset(scope);
				const QString folder = directory.filePath("project");
				check(QDir().mkpath(folder), "cannot create native PNG toast project");
				project = QDir(folder).filePath("scene.miproject");
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(project);
				global::_app->project_name = StringType("legacy PNG toast");
				global::_app->project_video_width = IntType(64);
				global::_app->project_video_height = IntType(66);
				global::_app->project_tempo = IntType(30);
				const IntType camera = new_tl(e_tl_type_CAMERA);
				check(ObjTypeOpt(obj_timeline, camera) != nullptr, "cannot create native PNG camera");
				tl_keyframe_add(ScopeAny(camera), IntType(10));
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				prepare();
				return true;
			}
			if (phase == 1)
			{
				auto* popup = ObjTypeOpt(obj_popup, global::_app->popup_exportmovie);
				if (!popup || global::_app->popup_current != popup->id)
					return true;
				action_toolbar_exportmovie_format(scope, StringType("png"));
				action_toolbar_exportmovie_frame_rate(scope, IntType(30));
				action_toolbar_export_renderer(scope, e_renderer_STANDARD);
				const auto range = ReadNativeMovieRange(popup->framespersecond.ToReal());
				check(range.selected && range.start == 0 && range.end == frames && range.frames == uint64_t(frames),
					"legacy PNG toast range differs");
				StartNativeMovieExport(scope, StringType(prefix + ".png"));
				check(lastExport.Active() && !lastExport.mcpStarted && lastExport.type == "image_sequence" &&
					lastExport.total == uint64_t(frames), "legacy PNG toast path did not start");
				phase = 2;
				return true;
			}
			check(lastExport.phase == ExportPhase::Succeeded && lastExport.frames == uint64_t(frames) &&
				global::_app->window_state != "export_movie", "native PNG toast export did not complete");
			const int digits = QString::number(frames).size();
			QStringList names;
			const QString stem = QFileInfo(prefix).fileName();
			for (int i = 1; i <= frames; ++i)
			{
				const QString name = stem + "_" + QString("%1.png").arg(i, digits, 10, QLatin1Char('0'));
				names.append(name);
				const QImage image(directory.filePath(name));
				check(!image.isNull() && image.width() == 64 && image.height() == 66, "native PNG toast output missing");
			}
			check(QDir(directory.path()).entryList(QStringList{stem + "_*.png"}, QDir::Files, QDir::Name) ==
				names, "native PNG toast output names differ");
			auto* toast = ObjTypeOpt(obj_toast, global::_app->toast_last.ToInt());
			check(toast && toast->variant == e_toast_POSITIVE &&
				toast->text == text_get({StringType("alert/export_movie")}) &&
				ds_list_size(toast->actions) == 3, "native PNG toast missing successful action");
			check(DsList(toast->actions).Value(IntType(1)).ToInt() == ID_open_url,
				"native PNG toast action not open result");
			const QString target = DsList(toast->actions).Value(IntType(2)).ToStr().QStr();
			const QString expected = directory.filePath(names.front());
			check(read(project) == projectBytes && !global::_app->project_changed &&
				global::_app->timeline_marker == IntType(1), "native PNG toast export changed authored project");
			if (frames == 3)
				check(target == expected && QFileInfo(target).isFile(), "short PNG toast control does not open first frame");
			else
				check(target == expected && QFileInfo(target).isFile(), "padded PNG toast did not target first frame");
			std::fprintf(stderr, "native legacy PNG toast %d-frame first SHA256 %s\n", frames,
				QCryptographicHash::hash(read(expected), QCryptographicHash::Sha256).toHex().constData());
			std::fflush(stderr);
			if (frames == 3)
			{
				frames = 10;
				prepare();
				return true;
			}
			std::fprintf(stderr, "native legacy PNG toast opens actual padded first frame\n");
			std::fflush(stderr);
			phase = -1;
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native legacy PNG toast failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeFontReloadFallbackTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_FONT_RELOAD_FALLBACK_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read native font reload fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 90000, "native font reload startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create native font reload fixture");
			const QString project = directory.filePath("text.miproject");
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_file = StringType(project);
			global::_app->project_name = StringType("font reload");
			const StringType bundledFont = fonts_directory + StringType("noto_regular.ttf");
			const QString source = bundledFont.QStr();
			const QByteArray fontBytes = read(source);
			const QString active = directory.filePath("restored.ttf");
			const QString control = directory.filePath("control.ttf");
			const QString absent = directory.filePath("temporarily-unavailable.ttf");
			check(QFile::copy(source, active) && QFile::copy(source, control) && read(active) == fontBytes &&
				read(control) == fontBytes, "cannot create native font copies");
			auto makeFont = [&](const QString& path) {
				const IntType id = new_res(scope, StringType(path), e_res_type_FONT);
				auto* resource = ObjTypeOpt(obj_resource, id);
				check(resource && resource->type == e_res_type_FONT, "cannot create native font resource");
				resource->loaded = true;
				res_load(ScopeAny(id));
				check(resource->ready && !resource->font_minecraft, "valid custom font did not load");
				return id;
			};
			const IntType activeId = makeFont(active), controlId = makeFont(control);
			auto* activeFont = ObjTypeOpt(obj_resource, activeId);
			const VarType activeSaveId = activeFont->save_id;
			const VarType controlSaveId = ObjTypeOpt(obj_resource, controlId)->save_id;
			const IntType textId = new_tl(e_tl_type_TEXT);
			auto* text = ObjTypeOpt(obj_timeline, textId);
			check(text != nullptr && !text->has_temp, "cannot create standalone native text");
			text->text_font = activeId;
			const VarType textSaveId = text->save_id;
			tl_update_list(scope);
			tl_update_matrix(scope);
			project_update_counts();
			const StringType sample("Native font reload: typography");
			const IntType preview = global::_app->res_preview;
			check(ObjTypeOpt(obj_preview, preview) != nullptr, "missing native resource preview");
			auto metrics = [&](IntType id) {
				auto* resource = ObjTypeOpt(obj_resource, id);
				check(resource && resource->ready && res_eval_font(id) == id, "font resource is not ready");
				std::array<double, 6> values{};
				const IntType oldFont = draw_get_font();
				const std::array<IntType, 3> fonts{resource->font, resource->font_no_aa, resource->font_preview};
				for (size_t i = 0; i < fonts.size(); ++i)
				{
					check(font_exists(fonts[i]), "missing native font atlas");
					draw_set_font(fonts[i]);
					values[i * 2] = string_width(sample);
					values[i * 2 + 1] = string_height(sample);
				}
				draw_set_font(oldFont);
				return values;
			};
			auto zoom = [&](IntType id) {
				idVar(preview, view_width) = IntType(640);
				idVar(preview, view_height) = IntType(480);
				idReal(preview, xyangle) = IntType(45);
				idReal(preview, zangle) = IntType(20);
				idReal(preview, fov) = IntType(45);
				preview_zoom_text(preview, sample, id);
				return double(idReal(preview, zoom));
			};
			const auto initial = metrics(activeId);
			const double initialZoom = zoom(activeId);
			check(initial == metrics(controlId) && initialZoom == zoom(controlId) && initial[0] > 0 &&
				initial[1] > 0 && std::isfinite(initialZoom), "native font controls differ");
			auto reload = [&]() {
				global::res_edit = activeId;
				action_res_reload(scope);
				check(ObjTypeOpt(obj_resource, activeId) == activeFont && activeFont->save_id == activeSaveId &&
					ObjTypeOpt(obj_timeline, textId) == text && text->text_font == activeId,
					"font reload changed resource identity or text binding");
			};
			check(QFile::rename(active, absent) && !QFileInfo::exists(active), "cannot move temporary font aside");
			reload();
			check(activeFont->font_minecraft && metrics(activeId) != initial,
				"missing font did not enter native Minecraft fallback");
			const double fallbackZoom = zoom(activeId);
			check(QFile::rename(absent, active) && read(active) == fontBytes, "cannot restore temporary font");
			reload();
			const auto restored = metrics(activeId);
			const double restoredZoom = zoom(activeId);
			check(restored == initial && restored == metrics(controlId), "restored custom glyph metrics differ from fresh control");
			check(!activeFont->font_minecraft && restoredZoom == initialZoom && restoredZoom == zoom(controlId),
				"font reload retained stale Minecraft scaling");
			std::fprintf(stderr, "native font reload initial zoom %.9f fallback zoom %.9f restored zoom %.9f metrics %.3f %.3f %.3f %.3f %.3f %.3f\n",
				initialZoom, fallbackZoom, restoredZoom, initial[0], initial[1], initial[2], initial[3], initial[4], initial[5]);
			std::fflush(stderr);
			check(project_save(scope), "cannot save native font reload project");
			const QByteArray saved = read(project);
			check(project_load(scope, StringType(project), true), "cannot reopen native font reload project");
			const IntType reopenedId = save_id_find(activeSaveId), reopenedControl = save_id_find(controlSaveId);
			auto* reopenedFont = ObjTypeOpt(obj_resource, reopenedId);
			auto* reopenedText = ObjTypeOpt(obj_timeline, save_id_find(textSaveId).ToInt());
			check(reopenedFont && !reopenedFont->font_minecraft && reopenedText && reopenedText->text_font == reopenedId &&
				metrics(reopenedId) == initial && metrics(reopenedControl) == initial && zoom(reopenedId) == initialZoom,
				"font reload native save/reopen did not restore valid font dimensions or binding");
			check(read(source) == fontBytes && read(active) == fontBytes && read(control) == fontBytes &&
				read(project) == saved && !QFileInfo::exists(absent), "native font reload changed file bytes");
			std::fprintf(stderr, "native font reload restores custom scaling without reopening\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr, "native font reload fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeFontReloadCacheTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_FONT_RELOAD_CACHE_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read native font cache fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 90000, "native font cache startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create native font cache fixture");
			const QString project = directory.filePath("text.miproject");
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_file = StringType(project);
			global::_app->project_name = StringType("font cache");
			const StringType notoFile = fonts_directory + StringType("noto_regular.ttf");
			const StringType rubikFile = fonts_directory + StringType("rubik_medium.ttf");
			const QString noto = notoFile.QStr(), rubik = rubikFile.QStr();
			const QByteArray notoBytes = read(noto), rubikBytes = read(rubik);
			check(!notoBytes.isEmpty() && !rubikBytes.isEmpty() && notoBytes != rubikBytes, "font cache controls identical");
			const QString active = directory.filePath("active.ttf"), control = directory.filePath("control.ttf");
			const QString unrelated = directory.filePath("unrelated.ttf");
			check(QFile::copy(noto, active) && QFile::copy(rubik, control) && QFile::copy(noto, unrelated),
				"cannot create native font cache copies");
			auto makeFont = [&](const QString& path) {
				const IntType id = new_res(scope, StringType(path), e_res_type_FONT);
				auto* resource = ObjTypeOpt(obj_resource, id);
				check(resource && resource->type == e_res_type_FONT, "cannot create native font cache resource");
				resource->loaded = true;
				res_load(ScopeAny(id));
				check(resource->ready && !resource->font_minecraft && font_exists(resource->font), "valid cache font did not load");
				return id;
			};
			const IntType activeId = makeFont(active), controlId = makeFont(control), unrelatedId = makeFont(unrelated);
			auto* activeFont = ObjTypeOpt(obj_resource, activeId);
			const VarType activeSaveId = activeFont->save_id;
			const StringType sample("Typography: Minecraft 123");
			auto makeText = [&](IntType font) {
				const IntType id = new_tl(e_tl_type_TEXT);
				auto* text = ObjTypeOpt(obj_timeline, id);
				check(text && !text->has_temp, "cannot create native cached text");
				text->text_font = font;
				text->value[e_value_TEXT] = sample;
				return id;
			};
			const IntType textId = makeText(activeId), freshId = makeText(controlId), otherId = makeText(unrelatedId);
			tl_update_list(scope);
			tl_update_matrix(scope);
			project_update_counts();
			const IntType preview = global::_app->res_preview;
			check(ObjTypeOpt(obj_preview, preview) != nullptr, "missing native cache preview");
			auto generate = [&](IntType owner, IntType font) {
				return render_generate_text(ScopeAny(owner), sample, font, false, StringType("center"),
					StringType("center"), true, IntType(1)) > 0;
			};
			auto textureId = [&](IntType owner, int slot) {
				const IntType id = idArr(owner, text_texture).Value(slot).ToInt();
				check(id != null_, "native text cache texture missing");
				return id;
			};
			auto atlas = [&](IntType owner, const QString& label, int slot) {
				const QString path = directory.filePath(label + QString::number(slot) + ".png");
				check(!QFileInfo::exists(path), "duplicate font cache fixture image");
				texture_export(textureId(owner, slot), StringType(path));
				const QImage image(path);
				check(!image.isNull() && image.width() > 0 && image.height() > 0, "native text atlas image missing");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			check(generate(textId, activeId) && generate(freshId, controlId) && generate(otherId, unrelatedId) &&
				generate(preview, activeId), "initial native text generation did not populate cache");
			const std::array<QImage, 2> initial{atlas(textId, "initial", 0), atlas(textId, "initial", 1)};
			const std::array<QImage, 2> fresh{atlas(freshId, "fresh", 0), atlas(freshId, "fresh", 1)};
			const std::array<QImage, 2> other{atlas(otherId, "other", 0), atlas(otherId, "other", 1)};
			const std::array<QImage, 2> previewBefore{atlas(preview, "preview-before", 0), atlas(preview, "preview-before", 1)};
			check(initial != fresh && other == initial && previewBefore == initial, "native font glyph controls differ unexpectedly");
			const std::array<IntType, 2> otherTextures{textureId(otherId, 0), textureId(otherId, 1)};
			check(!generate(textId, activeId) && !generate(freshId, controlId) && !generate(otherId, unrelatedId) &&
				!generate(preview, activeId), "unchanged font cache did not hit");
			check(QFile::remove(active) && QFile::copy(rubik, active) && read(active) == rubikBytes,
				"cannot replace disposable font with valid alternate");
			global::res_edit = activeId;
			action_res_reload(scope);
			check(ObjTypeOpt(obj_resource, activeId) == activeFont && activeFont->save_id == activeSaveId &&
				activeFont->ready && !activeFont->font_minecraft && font_exists(activeFont->font) &&
				ObjTypeOpt(obj_timeline, textId)->text_font == activeId, "native valid font reload changed identity or binding");
			const bool generated = generate(textId, activeId);
			const bool previewGenerated = generate(preview, activeId);
			const std::array<QImage, 2> restored{atlas(textId, "restored", 0), atlas(textId, "restored", 1)};
			const std::array<QImage, 2> previewRestored{atlas(preview, "preview-restored", 0), atlas(preview, "preview-restored", 1)};
			check(generated && previewGenerated && restored == fresh && previewRestored == fresh && restored != initial,
				"font reload did not regenerate exact fresh native glyph textures");
			check(!generate(otherId, unrelatedId) && !generate(freshId, controlId) &&
				textureId(otherId, 0) == otherTextures[0] && textureId(otherId, 1) == otherTextures[1] &&
				atlas(otherId, "other-after", 0) == other[0] && atlas(otherId, "other-after", 1) == other[1],
				"native font reload invalidated an unrelated cache");
			check(!generate(textId, activeId) && !generate(preview, activeId), "second unchanged font generation missed cache");
			check(read(noto) == notoBytes && read(rubik) == rubikBytes && read(active) == rubikBytes &&
				read(control) == rubikBytes && read(unrelated) == notoBytes, "font reload changed source or control files");
			std::fprintf(stderr, "native font cache initial %dx%d fresh %dx%d restored %dx%d timeline regenerated %d preview regenerated %d\n",
				initial[0].width(), initial[0].height(), fresh[0].width(), fresh[0].height(),
				restored[0].width(), restored[0].height(), int(generated), int(previewGenerated));
			std::fprintf(stderr, "native font cache refreshes only affected glyph textures after valid reload\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr, "native font cache fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeBlockSheetColormapReloadTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_BLOCK_SHEET_COLORMAP_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read block sheet fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 90000, "block sheet reload startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mc || !mc->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create block sheet fixture");
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_file = StringType(directory.filePath("colormaps.miproject"));
			global::_app->project_name = StringType("colormaps");
			const int cols = global::minecraft_block_sheet_size[e_block_sheet_STATIC16].Value(X_).ToInt();
			const int rows = global::minecraft_block_sheet_size[e_block_sheet_STATIC16].Value(Y_).ToInt();
			check(cols > 0 && cols <= 256 && rows > 0 && rows <= 256, "unexpected native block sheet dimensions");
			QImage sheet(cols * 16, rows * 16, QImage::Format_RGBA8888);
			check(!sheet.isNull(), "cannot create valid block sheet");
			for (int y = 0; y < sheet.height(); ++y)
				for (int x = 0; x < sheet.width(); ++x)
					sheet.setPixelColor(x, y, QColor(40 + (x / 16) % 180, 80 + (y / 16) % 150, 120, 255));
			const QString activePath = directory.filePath("active.png");
			const QString freshPath = directory.filePath("fresh.png");
			check(sheet.save(activePath, "PNG") && QFile::copy(activePath, freshPath), "cannot save block sheet controls");
			const QByteArray source = read(activePath);
			check(!source.isEmpty() && source == read(freshPath), "block sheet controls differ");
			auto ids = [](obj_resource* resource) {
				return std::array<IntType, 3>{resource->colormap_grass_texture, resource->colormap_foliage_texture,
					resource->colormap_dry_foliage_texture};
			};
			auto registered = [](IntType id) {
				return ds_map_exists(global::texture_res_map, id);
			};
			auto exportImage = [&](IntType id, const QString& name) {
				check(sprite_exists(id), "native block sheet texture missing");
				const QString path = directory.filePath(name + ".png");
				check(!QFileInfo::exists(path), "duplicate block sheet output");
				texture_export(id, StringType(path));
				QImage image(path);
				check(!image.isNull(), "cannot read native block sheet output");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			auto images = [&](const std::array<IntType, 3>& textures, const QString& label) {
				return std::array<QImage, 3>{
					exportImage(textures[0], label + "-grass"), exportImage(textures[1], label + "-foliage"),
					exportImage(textures[2], label + "-dry")};
			};
			const auto defaultIds = ids(mc);
			const auto defaultImages = images(defaultIds, "default-before");
			for (IntType id : defaultIds)
				check(sprite_exists(id), "default pack colormap missing");
			auto make = [&](const QString& path) {
				const IntType id = new_res(scope, StringType(path), e_res_type_BLOCK_SHEET);
				auto* resource = ObjTypeOpt(obj_resource, id);
				check(resource && resource->type == e_res_type_BLOCK_SHEET, "cannot create native block sheet");
				resource->loaded = true;
				res_load(ScopeAny(id));
				check(resource->ready, "native valid block sheet did not load");
				return id;
			};
			const IntType activeId = make(activePath), freshId = make(freshPath);
			auto* active = ObjTypeOpt(obj_resource, activeId);
			auto* fresh = ObjTypeOpt(obj_resource, freshId);
			const VarType saveId = active->save_id;
			const auto freshIds = ids(fresh);
			const auto freshImages = images(freshIds, "fresh");
			const auto freshPreview = exportImage(fresh->block_preview_texture, "fresh-preview");
			check(freshImages == defaultImages && freshPreview.size() == QSize(32, 32),
				"native fresh block sheet expected default colormaps and real preview");
			auto owned = [&](const std::array<IntType, 3>& textures) {
				for (IntType id : textures)
				{
					check(sprite_exists(id) && registered(id), "native block sheet owned colormap not registered");
					for (IntType other : defaultIds)
						check(id != other, "native block sheet aliases default colormap");
					for (IntType other : freshIds)
						check(id != other, "native block sheet aliases fresh control colormap");
				}
				check(textures[0] != textures[1] && textures[0] != textures[2] && textures[1] != textures[2],
					"native block sheet colormaps alias");
			};
			std::array<std::array<IntType, 3>, 3> retired;
			const auto initialIds = ids(active);
			owned(initialIds);
			check(images(initialIds, "initial") == freshImages &&
				exportImage(active->block_preview_texture, "initial-preview") == freshPreview,
				"native initial block sheet output differs from fresh control");
			const IntType registeredBefore = ds_map_size(global::texture_res_map);
			for (int round = 0; round < 3; ++round)
			{
				retired[round] = ids(active);
				global::res_edit = activeId;
				action_res_reload(scope);
				check(ObjTypeOpt(obj_resource, activeId) == active && active->save_id == saveId && active->ready,
					"native reload changed block sheet resource identity");
				const auto current = ids(active);
				owned(current);
				for (IntType id : current)
					for (int old = 0; old <= round; ++old)
						for (IntType previous : retired[old])
							check(id != previous, "native block sheet retained old owner ID");
				for (int old = 0; old <= round; ++old)
					for (IntType previous : retired[old])
						check(!sprite_exists(previous) && !registered(previous),
							"native reload kept a retired colormap owner");
				check(ds_map_size(global::texture_res_map) == registeredBefore,
					"native block sheet reload grew texture registry");
				std::fprintf(stderr, "native block sheet reload round=%d map=%lld\n", round + 1,
					static_cast<long long>(ds_map_size(global::texture_res_map)));
				const QString label = "reload-" + QString::number(round);
				check(images(current, label) == freshImages &&
					exportImage(active->block_preview_texture, label + "-preview") == freshPreview,
					"native block sheet reload changed colormap or rendered preview");
			}
			int alive = 0, mapped = 0;
			for (const auto& textures : retired)
				for (IntType id : textures)
				{
					alive += sprite_exists(id) ? 1 : 0;
					mapped += registered(id) ? 1 : 0;
				}
			check(alive == 0 && mapped == 0, "native reload retained retired colormap owners");
			check(ids(mc) == defaultIds && images(defaultIds, "default-after") == defaultImages &&
				ids(fresh) == freshIds && images(freshIds, "fresh-after") == freshImages &&
				exportImage(fresh->block_preview_texture, "fresh-preview-after") == freshPreview,
				"native reload changed unrelated or default pack textures");
			check(read(activePath) == source && read(freshPath) == source, "native reload changed source sheet bytes");
			std::fprintf(stderr, "native block sheet reload retired live=%d registered=%d map before=%lld after=%lld\n",
				alive, mapped, static_cast<long long>(registeredBefore),
				static_cast<long long>(ds_map_size(global::texture_res_map)));
			std::fprintf(stderr, "native block sheet reload releases retired colormaps with exact native preview\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr, "native block sheet reload fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeSmokeDirtyTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SMOKE_DIRTY_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read smoke dirty fixture: ") + path;
			return file.readAll();
		};
		auto row = [&](const QByteArray& bytes, const QString& id) {
			const QJsonDocument doc = QJsonDocument::fromJson(bytes);
			check(doc.isObject(), "native smoke dirty project invalid JSON");
			for (const auto& item : doc.object()["timelines"].toArray())
				if (item.toObject()["id"].toString() == id)
					return item.toObject();
			throw QString("native smoke dirty fixture row missing: ") + id;
		};
		try
		{
			check(deadline.elapsed() < 90000, "native smoke dirty startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mc || !mc->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create smoke dirty fixture");
			const QString sourceFolder = directory.filePath("source");
			const QString targetFolder = directory.filePath("target");
			check(QDir().mkpath(sourceFolder) && QDir().mkpath(targetFolder), "cannot create owned smoke dirty projects");
			const QString source = QDir(sourceFolder).filePath("source.miproject");
			const QString target = QDir(targetFolder).filePath("target.miproject");
			auto reset = [&](const QString& file, const QString& folder, const QString& name) {
				project_reset(scope);
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(file);
				global::_app->project_name = StringType(name);
			};
			auto camera = [&](const QString& name) {
				const IntType id = new_tl(e_tl_type_CAMERA);
				auto* tl = ObjTypeOpt(obj_timeline,id);
				check(tl, "cannot create smoke dirty camera");
				tl->name = StringType(name);
				tl_keyframe_add(ScopeAny(id), IntType(10));
				return tl->save_id.ToStr().QStr();
			};
			auto update = [&]() {
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
			};
			reset(target,targetFolder,"smoke dirty target");
			const QString targetCamera = camera("target camera");
			update();
			check(project_save(scope), "cannot save target smoke dirty project");
			const QByteArray targetBytes = read(target);
			check(row(targetBytes,targetCamera)["name"].toString() == "target camera", "target camera missing");
			reset(source,sourceFolder,"smoke dirty source");
			const QString sourceCamera = camera("unrelated camera");
			const auto oldIds = Object::GetAll(ID_obj_timeline);
			auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
			check(bench, "native smoke dirty bench missing");
			const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
			const VarType oldShape = bench->shape_type;
			bench->shape_type = e_shape_type_CUBE;
			global::_app->bench_tab = e_bench_tab_SHAPE;
			global::_app->setting_place_new = false;
			action_bench_create(scope, e_bench_button_CREATE);
			global::_app->bench_tab = oldTab;
			global::_app->setting_place_new = oldPlace;
			bench->shape_type = oldShape;
			obj_timeline* cube = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!oldIds.contains(id))
					if (auto* tl = ObjTypeOpt(obj_timeline,id); tl && tl->type == e_tl_type_CUBE)
						cube = tl;
			check(cube, "cannot create ordinary smoke cube");
			cube->name = StringType("smoke cube");
			const QString cubeId = cube->save_id.ToStr().QStr();
			auto select = [&]() {
				auto* tl = ObjTypeOpt(obj_timeline,save_id_find(StringType(cubeId)).ToInt());
				check(tl && tl->type == e_tl_type_CUBE, "native smoke cube missing");
				tl_deselect_all();
				tl_select(ScopeAny(tl->id));
				app_update_tl_edit(scope);
				return tl;
			};
			cube = select();
			action_tl_frame_smoke_enabled(scope, true);
			action_tl_frame_smoke_density(scope, RealType(175), false);
			update();
			global::_app->timeline_marker = IntType(7);
			check(project_save(scope), "cannot save original smoke dirty project");
			check(project_load(scope,StringType(source),true), "cannot reopen original smoke dirty project");
			cube = select();
			global::_app->timeline_marker = IntType(7);
			check(project_save(scope) && !global::_app->project_changed, "cannot establish clean source");
			const QByteArray original = read(source);
			const QJsonObject originalCube = row(original,cubeId);
			const QJsonObject originalCamera = row(original,sourceCamera);
			check(originalCube["smoke_sim_enabled"].toBool() && originalCube["smoke_sim_density"].toDouble()==1.75 &&
				cube->smoke_sim_density.ToReal()==1.75 && originalCamera["name"].toString()=="unrelated camera",
				"native authored initial smoke density or camera missing");
			const auto historyAmount = global::_app->history_amount;
			const auto historyPos = global::_app->history_pos;
			auto* other = ObjTypeOpt(obj_timeline,save_id_find(StringType(sourceCamera)).ToInt());
			check(other && !(other->selected > 0) && cube->selected > 0, "native smoke selection incorrect");
			action_tl_frame_smoke_density(scope, RealType(175), false);
			check(cube->smoke_sim_density.ToReal()==1.75 && !global::_app->project_changed &&
				global::_app->history_amount==historyAmount && global::_app->history_pos==historyPos &&
				read(source)==original, "native no-op density changed clean scene");
			action_tl_frame_smoke_density(scope, RealType(225), false);
			const bool dirty = global::_app->project_changed > 0;
			check(cube->smoke_sim_density.ToReal()==2.25 && cube->selected > 0 && !(other->selected > 0) &&
				global::_app->timeline_marker==7 && global::_app->history_amount==historyAmount &&
				global::_app->history_pos==historyPos && read(source)==original && read(target)==targetBytes,
				"native density action changed unrelated scene, history, or disk");
			std::fprintf(stderr,"native smoke dirty after density edit dirty=%d value=%.2f marker=%.2f\n",
				int(dirty),cube->smoke_sim_density.ToReal(),global::_app->timeline_marker.ToReal());
			std::fflush(stderr);
			const QString expectedText = text_get({StringType("question/confirm_open"),global::_app->project_name}).ToStr().QStr();
			const QString cancelText = text_get({StringType("question/cancel")}).ToStr().QStr();
			bool modalSeen = false, expectedModal = false;
			QTimer dismiss;
			QObject::connect(&dismiss,&QTimer::timeout,[&]() {
				auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
				if (!box)
					return;
				modalSeen = true;
				for (auto* button : box->buttons())
					if (box->windowTitle()=="Mine-imator" && box->text()==expectedText &&
						box->buttonRole(button)==QMessageBox::RejectRole && button->text()==cancelText)
					{
						expectedModal = true;
						dismiss.stop();
						button->click();
						return;
					}
				dismiss.stop();
				std::fprintf(stderr,"unexpected smoke dirty modal: %s / %s\n",qPrintable(box->windowTitle()),qPrintable(box->text()));
				box->reject();
			});
			dismiss.start(20);
			const bool opened = action_toolbar_open(scope,StringType(target));
			dismiss.stop();
			std::fprintf(stderr,"native smoke dirty open result=%d modal=%d expected=%d\n",int(opened),int(modalSeen),int(expectedModal));
			std::fflush(stderr);
			check(dirty && modalSeen && expectedModal && !opened &&
				global::_app->project_file==StringType(source) && global::_app->project_changed>0 &&
				cube->smoke_sim_density.ToReal()==2.25 && cube->selected>0 && !(other->selected>0) &&
				global::_app->timeline_marker==7 && global::_app->history_amount==historyAmount &&
				global::_app->history_pos==historyPos && read(source)==original && read(target)==targetBytes &&
				!ObjTypeOpt(obj_timeline,save_id_find(StringType(targetCamera)).ToInt()),
				"native smoke dirty cancel did not preserve edited source");
			check(project_save(scope) && !global::_app->project_changed, "explicit density save failed");
			const QByteArray explicitSave = read(source);
			QJsonObject wanted = originalCube;
			wanted["smoke_sim_density"] = 2.25;
			check(row(explicitSave,cubeId)==wanted && row(explicitSave,sourceCamera)==originalCamera &&
				read(target)==targetBytes, "explicit density save changed unrelated authored rows");
			check(project_load(scope,StringType(source),true), "cannot reopen explicit density save");
			cube = select();
			check(cube->smoke_sim_density.ToReal()==2.25 && !global::_app->project_changed && read(source)==explicitSave,
				"native explicit density did not survive reopen");
			auto checkState = [&](const QByteArray& expected, RealType historyCount, RealType historyAt, bool dirtyState) {
				auto* unchanged = ObjTypeOpt(obj_timeline,save_id_find(StringType(sourceCamera)).ToInt());
				check(global::_app->project_file==StringType(source) && cube->selected>0 &&
					unchanged && !(unchanged->selected>0) && global::_app->timeline_marker==7 &&
					global::_app->history_amount==historyCount && global::_app->history_pos==historyAt &&
					(global::_app->project_changed>0)==dirtyState && read(source)==expected &&
					read(target)==targetBytes, "smoke control changed unrelated editor state or disk");
			};
			auto control = [&](const char* key, VarType obj_timeline::*field, const VarType& value,
				const QJsonValue& serialized, auto action) {
				const QByteArray before = read(source);
				const auto hCount = global::_app->history_amount, hPos = global::_app->history_pos;
				checkState(before,hCount,hPos,false);
				check(cube->*field!=value, QString("smoke control fixture unchanged: ")+key);
				action();
				check(cube->*field==value, QString("smoke control value mismatch: ")+key);
				checkState(before,hCount,hPos,true);
				check(project_save(scope) && !global::_app->project_changed, QString("smoke control save failed: ")+key);
				const QByteArray after = read(source);
				QJsonObject expected = row(before,cubeId);
				expected[key] = serialized;
				check(row(after,cubeId)==expected && row(after,sourceCamera)==originalCamera &&
					read(target)==targetBytes, QString("smoke control changed unrelated saved rows: ")+key);
				check(project_load(scope,StringType(source),true), QString("smoke control reopen failed: ")+key);
				cube = select();
				check(cube->*field==value, QString("smoke control persisted value mismatch: ")+key);
				const auto reopenedCount = global::_app->history_amount, reopenedPos = global::_app->history_pos;
				checkState(after,reopenedCount,reopenedPos,false);
				action();
				check(cube->*field==value, QString("smoke control no-op changed value: ")+key);
				checkState(after,reopenedCount,reopenedPos,false);
				std::fprintf(stderr,"native smoke control %s edit dirty, no-op clean, exact save and reopen\n",key);
			};
			control("smoke_sim_density",&obj_timeline::smoke_sim_density,VarType(5.0),QJsonValue(5.0),[&]() {
				action_tl_frame_smoke_density(scope,RealType(275),true);
			});
			const RealType buoyancy = cube->smoke_sim_buoyancy==1.5 ? 125.0 : 150.0;
			control("smoke_sim_buoyancy",&obj_timeline::smoke_sim_buoyancy,VarType(buoyancy/100.0),
				QJsonValue(buoyancy/100.0),[&]() { action_tl_frame_smoke_buoyancy(scope,buoyancy,false); });
			const RealType dissipation = cube->smoke_sim_dissipation==0.875 ? 75.0 : 87.5;
			control("smoke_sim_dissipation",&obj_timeline::smoke_sim_dissipation,VarType(dissipation/100.0),
				QJsonValue(dissipation/100.0),[&]() { action_tl_frame_smoke_dissipation(scope,dissipation,false); });
			const RealType emission = cube->smoke_sim_emission_strength==2.25 ? 175.0 : 225.0;
			control("smoke_sim_emission_strength",&obj_timeline::smoke_sim_emission_strength,VarType(emission/100.0),
				QJsonValue(emission/100.0),[&]() { action_tl_frame_smoke_emission_strength(emission,false); });
			const bool emitSmoke = !(cube->smoke_sim_emit>0);
			control("smoke_sim_emit",&obj_timeline::smoke_sim_emit,VarType(emitSmoke),QJsonValue(emitSmoke),
				[&]() { action_tl_frame_smoke_emit(scope,emitSmoke); });
			const bool preview = !(cube->smoke_sim_live_preview>0);
			control("smoke_sim_live_preview",&obj_timeline::smoke_sim_live_preview,VarType(preview),QJsonValue(preview),
				[&]() { action_tl_frame_smoke_live_preview(scope,preview); });
			const QByteArray beforeDisable = read(source);
			const QJsonObject expectedEnabled = row(beforeDisable,cubeId);
			QJsonObject expectedDisabled = expectedEnabled;
			expectedDisabled["smoke_sim_enabled"] = false;
			const auto disableCount = global::_app->history_amount, disablePos = global::_app->history_pos;
			action_tl_frame_smoke_enabled(scope,true);
			checkState(beforeDisable,disableCount,disablePos,false);
			action_tl_frame_smoke_enabled(scope,false);
			check(!(cube->smoke_sim_enabled>0),"native smoke did not disable");
			checkState(beforeDisable,disableCount,disablePos,true);
			check(project_save(scope) && !global::_app->project_changed,"native smoke disable save failed");
			const QByteArray disabled = read(source);
			check(row(disabled,cubeId)==expectedDisabled &&
				row(disabled,sourceCamera)==originalCamera && read(target)==targetBytes,
				"native smoke disabled row changed authored settings or unrelated saved data");
			check(project_load(scope,StringType(source),true),"native smoke disabled reopen failed");
			cube = select();
			check(!(cube->smoke_sim_enabled>0),"native smoke disabled state not restored");
			const auto disabledCount = global::_app->history_amount, disabledPos = global::_app->history_pos;
			action_tl_frame_smoke_enabled(scope,false);
			checkState(disabled,disabledCount,disabledPos,false);
			action_tl_frame_smoke_enabled(scope,true);
			check(cube->smoke_sim_enabled>0,"native smoke did not reenable");
			checkState(disabled,disabledCount,disabledPos,true);
			check(project_save(scope) && !global::_app->project_changed,"native smoke enable save failed");
			const QByteArray enabled = read(source);
			check(row(enabled,cubeId)==expectedEnabled &&
				row(enabled,sourceCamera)==originalCamera && read(target)==targetBytes,
				"native smoke reenabled row changed authored settings or unrelated saved data");
			check(project_load(scope,StringType(source),true),"native smoke enabled reopen failed");
			cube = select();
			check(cube->smoke_sim_enabled>0,"native smoke enabled state not restored");
			action_tl_frame_smoke_enabled(scope,true);
			check(!global::_app->project_changed && read(source)==enabled,"native smoke enabled no-op changed clean project");
			std::fprintf(stderr,"native smoke controls mark only authored edits dirty; open cancel preserves edit, explicit save and reopen preserve unrelated rows\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr,"native smoke dirty fixture failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeSmokeShapePersistenceTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SMOKE_SHAPE_PERSIST_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read smoke persistence fixture: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 90000, "native smoke shape startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mc || !mc->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create smoke shape fixture");
			const QString file = directory.filePath("smoke-shapes.miproject");
			global::_app->project_folder = StringType(directory.path());
			global::_app->project_file = StringType(file);
			global::_app->project_name = StringType("smoke shapes");
			auto createShape = [&](IntType shape, IntType type) -> obj_timeline* {
				const auto before = Object::GetAll(ID_obj_timeline);
				auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
				check(bench, "native shape bench missing");
				const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
				const VarType oldShape = bench->shape_type;
				bench->shape_type = shape;
				global::_app->bench_tab = e_bench_tab_SHAPE;
				global::_app->setting_place_new = false;
				action_bench_create(scope, e_bench_button_CREATE);
				global::_app->bench_tab = oldTab;
				global::_app->setting_place_new = oldPlace;
				bench->shape_type = oldShape;
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (!before.contains(id))
						if (auto* tl = ObjTypeOpt(obj_timeline, id); tl && tl->type == type)
							return tl;
				throw QString("native smoke shape creation failed");
			};
			auto fields = [](obj_timeline* tl) {
				return QJsonObject{
					{"smoke_sim_enabled",tl->smoke_sim_enabled > 0},
					{"smoke_sim_emit",tl->smoke_sim_emit > 0},
					{"smoke_sim_live_preview",tl->smoke_sim_live_preview > 0},
					{"smoke_sim_density",tl->smoke_sim_density.ToReal()},
					{"smoke_sim_buoyancy",tl->smoke_sim_buoyancy.ToReal()},
					{"smoke_sim_dissipation",tl->smoke_sim_dissipation.ToReal()},
					{"smoke_sim_emission_strength",tl->smoke_sim_emission_strength.ToReal()},
					{"smoke_sim_resolution",tl->smoke_sim_resolution.ToReal()},
					{"smoke_sim_baked",tl->smoke_sim_baked > 0},
					{"smoke_sim_affect_simulations",tl->smoke_sim_affect_simulations > 0}};
			};
			const std::array<IntType, 6> shapeTypes{e_shape_type_CUBE,e_shape_type_SPHERE,e_shape_type_CYLINDER,
				e_shape_type_CONE,e_shape_type_SURFACE,e_shape_type_CUBE};
			const std::array<IntType, 6> types{e_tl_type_CUBE,e_tl_type_SPHERE,e_tl_type_CYLINDER,
				e_tl_type_CONE,e_tl_type_SURFACE,e_tl_type_CUBE};
			const std::array<QString, 6> names{"cube","sphere","cylinder","cone","legacy surface","disabled cube"};
			std::array<QString, 6> saveIds;
			std::array<QJsonObject, 6> authored;
			std::array<obj_timeline*, 6> shapes{};
			for (int i = 0; i < 6; ++i)
			{
				auto* tl = createShape(shapeTypes[i], types[i]);
				shapes[i] = tl;
				tl->name = StringType(names[i]);
				saveIds[i] = tl->save_id.ToStr().QStr();
				check(!saveIds[i].isEmpty(), "native smoke shape missing save id");
				if (i < 5)
				{
					tl_deselect_all();
					tl_select(ScopeAny(tl->id));
					app_update_tl_edit(scope);
					action_tl_frame_smoke_enabled(scope, true);
					action_tl_frame_smoke_emit(scope, i != 2);
					action_tl_frame_smoke_live_preview(scope, i % 2 == 0);
					action_tl_frame_smoke_density(scope, RealType(175 + i * 25), false);
					action_tl_frame_smoke_buoyancy(scope, RealType(75 + i * 25), false);
					action_tl_frame_smoke_dissipation(scope, RealType(75 + i * 5), false);
					action_tl_frame_smoke_emission_strength(RealType(150 + i * 25), false);
				}
				authored[i] = fields(tl);
				if (i < 5)
					check(authored[i]["smoke_sim_enabled"].toBool() &&
						authored[i]["smoke_sim_density"].toDouble() == (175 + i * 25) / 100.0 &&
						authored[i]["smoke_sim_buoyancy"].toDouble() == (75 + i * 25) / 100.0 &&
						authored[i]["smoke_sim_dissipation"].toDouble() == (75 + i * 5) / 100.0 &&
						authored[i]["smoke_sim_emission_strength"].toDouble() == (150 + i * 25) / 100.0 &&
						authored[i]["smoke_sim_emit"].toBool() == (i != 2) &&
						authored[i]["smoke_sim_live_preview"].toBool() == (i % 2 == 0),
						"native smoke actions did not set authored controls");
			}
			const QJsonObject defaults = authored[5];
			check(!defaults["smoke_sim_enabled"].toBool(), "disabled shape unexpectedly enabled");
			tl_update_list(scope);
			tl_update_matrix(scope);
			project_update_counts();
			global::_app->timeline_marker = IntType(1);
			auto firstAtlas = [&](obj_timeline* tl, const QString& label) {
				const IntType res = tl->smoke_sim_resolution.ToInt();
				check(smoke_simulation_reset(tl->id, res, res, res) > 0, "cannot reset smoke simulation");
				check(volume_simulation_live_update(Scope<obj_timeline>(tl->id), tl->id) > 0,
					"native smoke first step did not update");
				const auto info = smoke_simulation_info(tl->id);
				check(info.Value(4) > 0 && sprite_exists(tl->smoke_sim_surface),
					"native smoke first step has no active density");
				const QString path = directory.filePath(label + ".png");
				texture_export(tl->smoke_sim_surface, StringType(path));
				const QImage image(path);
				check(!image.isNull(), "cannot read native smoke density atlas");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			const QImage initialAtlas = firstAtlas(shapes[0], "first");
			check(firstAtlas(shapes[0], "repeat") == initialAtlas, "native smoke first step is not deterministic");
			tl_deselect_all();
			check(project_save(scope), "native smoke shape save failed");
			const QByteArray original = read(file);
			const QJsonDocument document = QJsonDocument::fromJson(original);
			check(document.isObject(), "native smoke shape project is not JSON");
			const QJsonArray timelines = document.object()["timelines"].toArray();
			for (int i = 0; i < 6; ++i)
			{
				QJsonObject row;
				for (const auto& value : timelines)
					if (value.toObject()["id"].toString() == saveIds[i])
						row = value.toObject();
				check(!row.isEmpty(), "native smoke shape missing from project");
				QJsonObject saved;
				for (const QString& key : authored[i].keys())
					if (row.contains(key))
						saved.insert(key, row[key]);
				if (i < 5)
					check(saved == authored[i], "native authored smoke controls did not serialize exactly");
				else
					check(saved.isEmpty(), "disabled default shape wrote unexpected smoke fields");
			}
			check(project_load(scope, StringType(file), true), "native smoke shape reopen failed");
			for (int i = 0; i < 6; ++i)
			{
				auto* tl = ObjTypeOpt(obj_timeline, save_id_find(StringType(saveIds[i])).ToInt());
				check(tl && tl->type == types[i], "native smoke shape identity or type lost");
				check(fields(tl) == authored[i], "native smoke shape reopened settings differ");
				shapes[i] = tl;
			}
			global::_app->timeline_marker = IntType(1);
			check(firstAtlas(shapes[0], "reopened") == initialAtlas,
				"native reopened cube first step density atlas differs");
			const QString resavedFile = directory.filePath("smoke-shapes-resaved.miproject");
			check(project_save(scope, StringType(resavedFile)), "native reopened smoke shape resave failed");
			const QJsonDocument resaved = QJsonDocument::fromJson(read(resavedFile));
			check(resaved.isObject(), "native smoke shape resave is not JSON");
			auto savedRows = [&](const QJsonArray& rows) {
				QJsonObject result;
				for (const auto& value : rows)
				{
					const auto row = value.toObject();
					const QString id = row["id"].toString();
					for (int i = 0; i < 6; ++i)
						if (id == saveIds[i])
						{
							QJsonObject smoke;
							for (const QString& key : authored[i].keys())
								if (row.contains(key))
									smoke.insert(key, row[key]);
							result.insert(id, smoke);
						}
				}
				return result;
			};
			check(savedRows(resaved.object()["timelines"].toArray()) == savedRows(timelines),
				"native smoke shape resave changed serialized controls");
			check(read(file) == original, "native smoke shape reopen altered source bytes");
			std::fprintf(stderr, "native smoke shape atlas %dx%d exact deterministic first step\n",
				initialAtlas.width(),initialAtlas.height());
			std::fprintf(stderr, "native smoke shapes preserve authored controls and exact first-step density atlas on reopen\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr, "native smoke shape fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeSmokeBakeDirtyTest()
	{
		static const bool failure = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SMOKE_BAKE_FAIL_TEST") == 1;
		static const bool enabled = failure || qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SMOKE_BAKE_DIRTY_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read smoke bake dirty fixture: ") + path;
			return file.readAll();
		};
		auto row = [&](const QByteArray& bytes, const QString& id) {
			const QJsonDocument doc = QJsonDocument::fromJson(bytes);
			check(doc.isObject(), "native smoke bake dirty project invalid JSON");
			for (const auto& item : doc.object()["timelines"].toArray())
				if (item.toObject()["id"].toString() == id)
					return item.toObject();
			throw QString("native smoke bake dirty fixture row missing: ") + id;
		};
		try
		{
			check(deadline.elapsed() < 90000, "native smoke bake dirty startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mc || !mc->ready)
				return true;
			done = true;
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			QTemporaryDir directory;
			check(directory.isValid(), "cannot create smoke bake dirty fixture");
			const QString sourceFolder = directory.filePath("source");
			const QString targetFolder = directory.filePath("target");
			check(QDir().mkpath(sourceFolder) && QDir().mkpath(targetFolder), "cannot create owned smoke bake dirty projects");
			const QString source = QDir(sourceFolder).filePath("source.miproject");
			const QString target = QDir(targetFolder).filePath("target.miproject");
			auto reset = [&](const QString& file, const QString& folder, const QString& name) {
				project_reset(scope);
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(file);
				global::_app->project_name = StringType(name);
			};
			auto camera = [&](const QString& name) {
				const IntType id = new_tl(e_tl_type_CAMERA);
				auto* tl = ObjTypeOpt(obj_timeline,id);
				check(tl, "cannot create smoke bake dirty camera");
				tl->name = StringType(name);
				tl_keyframe_add(ScopeAny(id), IntType(2));
				return tl->save_id.ToStr().QStr();
			};
			auto update = [&]() {
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
			};
			reset(target,targetFolder,"smoke bake dirty target");
			const QString targetCamera = camera("target camera");
			update();
			check(project_save(scope), "cannot save target smoke bake dirty project");
			const QByteArray targetBytes = read(target);
			check(row(targetBytes,targetCamera)["name"].toString() == "target camera", "target camera missing");
			reset(source,sourceFolder,"smoke bake dirty source");
			const QString sourceCamera = camera("unrelated camera");
			const auto oldIds = Object::GetAll(ID_obj_timeline);
			auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
			check(bench, "native smoke bake dirty bench missing");
			const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
			const VarType oldShape = bench->shape_type;
			bench->shape_type = e_shape_type_CUBE;
			global::_app->bench_tab = e_bench_tab_SHAPE;
			global::_app->setting_place_new = false;
			action_bench_create(scope, e_bench_button_CREATE);
			global::_app->bench_tab = oldTab;
			global::_app->setting_place_new = oldPlace;
			bench->shape_type = oldShape;
			obj_timeline* cube = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!oldIds.contains(id))
					if (auto* tl = ObjTypeOpt(obj_timeline,id); tl && tl->type == e_tl_type_CUBE)
						cube = tl;
			check(cube, "cannot create ordinary smoke cube");
			cube->name = StringType("smoke cube");
			const QString cubeId = cube->save_id.ToStr().QStr();
			auto select = [&]() {
				auto* tl = ObjTypeOpt(obj_timeline,save_id_find(StringType(cubeId)).ToInt());
				check(tl && tl->type == e_tl_type_CUBE, "native smoke cube missing");
				tl_deselect_all();
				tl_select(ScopeAny(tl->id));
				app_update_tl_edit(scope);
				return tl;
			};
			cube = select();
			action_tl_frame_smoke_enabled(scope, true);
			action_tl_frame_smoke_emit(scope,true);
			action_tl_frame_smoke_live_preview(scope,false);
			action_tl_frame_smoke_density(scope,RealType(175),false);
			action_tl_frame_smoke_buoyancy(scope,RealType(75),false);
			action_tl_frame_smoke_dissipation(scope,RealType(85),false);
			update();
			global::_app->timeline_marker = IntType(1);
			check(project_save(scope), "cannot save original unbaked smoke scene");
			check(project_load(scope,StringType(source),true), "cannot reopen unbaked smoke scene");
			cube = select();
			global::_app->timeline_marker = IntType(1);
			check(project_save(scope) && !global::_app->project_changed, "cannot establish clean smoke bake project");
			const QByteArray unbaked = read(source);
			const QJsonObject sourceCube = row(unbaked,cubeId);
			const QJsonObject sourceCameraRow = row(unbaked,sourceCamera);
			check(sourceCube["smoke_sim_enabled"].toBool() && sourceCube["smoke_sim_baked"].isBool() &&
				!sourceCube["smoke_sim_baked"].toBool() && !sourceCube["smoke_sim_live_preview"].toBool() &&
				cube->smoke_sim_enabled>0 && !(cube->smoke_sim_baked>0) && !(cube->smoke_sim_live_preview>0),
				"native unbaked smoke settings mismatch");
			check(!cubeId.isEmpty() && cubeId!="." && cubeId!=".." && !cubeId.contains('/') && !cubeId.contains('\\'),
				"native smoke bake save id unsafe");
			const QFileInfo ownedRoot(directory.path());
			check(ownedRoot.isDir() && !ownedRoot.isSymLink() &&
				ownedRoot.canonicalFilePath()==directory.path(), "native smoke bake fixture root not canonical");
			const QString cacheRoot = sourceFolder+"/.mine-imator-volume-cache";
			const QString cacheDir = cacheRoot+"/"+cubeId;
			check(!QFileInfo(cacheRoot).exists() && !QFileInfo(cacheRoot).isSymLink() &&
				QFileInfo(sourceFolder).canonicalFilePath()==sourceFolder && sourceFolder.startsWith(directory.path()+"/"),
				"native smoke bake cache root not fresh and owned");
			std::array<QString,3> paths;
			auto checkPaths = [&]() {
				check(QDir::cleanPath(volume_simulation_bake_cache_directory(
					Scope<obj_timeline>(cube->id),cube->id).QStr())==cacheDir &&
					cacheDir.startsWith(directory.path()+"/"), "native smoke bake cache escaped fixture");
				for (int frame=0;frame<3;++frame)
				{
					paths[frame]=QDir::cleanPath(volume_simulation_bake_cache_path(
						Scope<obj_timeline>(cube->id),cube->id,frame).QStr());
					check(paths[frame]==cacheDir+"/frame_"+QString::number(frame)+".vxsmoke" &&
						!QFileInfo(paths[frame]).isSymLink(), "native smoke bake unsafe frame file");
				}
			};
			checkPaths();
			auto checkState = [&](const QByteArray& expected, bool wantedBaked, RealType hCount, RealType hPos, bool dirty, const QString& label) {
				auto* cameraObject = ObjTypeOpt(obj_timeline,save_id_find(StringType(sourceCamera)).ToInt());
				check(global::_app->project_file==StringType(source) &&
					QDir::cleanPath(global::_app->project_folder.QStr())==sourceFolder &&
					(global::_app->project_changed>0)==dirty && cube->selected>0 && cameraObject && !(cameraObject->selected>0) &&
					global::_app->timeline_marker==1 && global::_app->history_amount==hCount &&
					global::_app->history_pos==hPos && (cube->smoke_sim_baked>0)==wantedBaked &&
					!(cube->smoke_sim_live_preview>0) && read(source)==expected &&
					read(target)==targetBytes, label+" changed editor or persisted state");
			};
			auto seedRuntime = [&]() {
				smoke_simulation_frame_begin(cube->id,1);
				smoke_simulation_frame_end(cube->id,1.0/30.0,cube->smoke_sim_density,
					cube->smoke_sim_buoyancy,cube->smoke_sim_dissipation);
				check(smoke_simulation_info(cube->id).Value(4)>0,"native runtime smoke seed missing");
			};
			auto runtimeOnlyClear = [&](const char* label, auto action) {
				const auto hc=global::_app->history_amount, hp=global::_app->history_pos;
				seedRuntime();
				action();
				check(smoke_simulation_info(cube->id).Value(4)==0 && !QFileInfo(cacheRoot).exists(),
					QString("native unbaked runtime-only clear failed: ")+label);
				checkState(unbaked,false,hc,hp,false,QString(label));
				std::fprintf(stderr,"native smoke bake dirty %s unbaked runtime reset no authored change\n",label);
			};
			runtimeOnlyClear("reset",[]{ action_tl_frame_smoke_reset(); });
			runtimeOnlyClear("free",[]{ action_tl_frame_smoke_bake_free(); });
			std::array<QByteArray,3> cache;
			auto readCache = [&]() {
				checkPaths();
				check(QFileInfo(cacheDir).canonicalFilePath()==cacheDir &&
					QDir(cacheDir).entryList(QDir::Files | QDir::NoDotAndDotDot).size()==3,
					"native cache directory does not contain exactly three owned frames");
				for (int frame=0;frame<3;++frame)
				{
					check(QFileInfo(paths[frame]).canonicalFilePath()==paths[frame],"native cache path not canonical");
					cache[frame]=read(paths[frame]);
					QByteArray index(4,'\0');
					index[0]=char(frame);
					check(cache[frame].size()==20+32*32*32 && cache[frame].left(4)=="VXSM" &&
						cache[frame].mid(16,4)==index, "native smoke bake frame bytes invalid");
				}
			};
			auto exactCache = [&]() {
				checkPaths();
				check(QFileInfo(cacheDir).canonicalFilePath()==cacheDir &&
					QDir(cacheDir).entryList(QDir::Files | QDir::NoDotAndDotDot).size()==3, "native cache frame count changed");
				for (int frame=0;frame<3;++frame)
					check(QFileInfo(paths[frame]).canonicalFilePath()==paths[frame] &&
						read(paths[frame])==cache[frame],"native owned cache changed unexpectedly");
			};
			auto bake = [&]() {
				checkPaths();
				global::_app->timeline_length=IntType(2);
				action_tl_frame_smoke_bake();
			};
			auto atlas = [&](const QString& label) {
				check(global::_app->timeline_marker==1 &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)>0 &&
					smoke_simulation_info(cube->id).Value(4)>0 && sprite_exists(cube->smoke_sim_surface),
					"native baked cache atlas missing");
				const QString imagePath=directory.filePath(label+".png");
				check(!QFileInfo(imagePath).exists() && !QFileInfo(imagePath).isSymLink(),
					"native baked density fixture path occupied");
				texture_export(cube->smoke_sim_surface,StringType(imagePath));
				QImage image(imagePath);
				check(!image.isNull(),"cannot read native baked atlas");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			auto cancelOpen = [&](const char* label, const QByteArray& saved, bool wantedBaked, RealType hc, RealType hp) {
				const QString expectedText=text_get({StringType("question/confirm_open"),global::_app->project_name}).ToStr().QStr();
				const QString cancelText=text_get({StringType("question/cancel")}).ToStr().QStr();
				bool modalSeen=false, expectedModal=false;
				QTimer dismiss;
				QObject::connect(&dismiss,&QTimer::timeout,[&]() {
					auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
					if (!box)
						return;
					modalSeen=true;
					for (auto* button:box->buttons())
						if (box->windowTitle()=="Mine-imator" && box->text()==expectedText &&
							box->buttonRole(button)==QMessageBox::RejectRole && button->text()==cancelText)
						{
							expectedModal=true;
							dismiss.stop();
							button->click();
							return;
						}
					dismiss.stop();
					std::fprintf(stderr,"unexpected smoke bake dirty modal: %s / %s\n",qPrintable(box->windowTitle()),qPrintable(box->text()));
					box->reject();
				});
				dismiss.start(20);
				const bool opened=action_toolbar_open(scope,StringType(target));
				dismiss.stop();
				std::fprintf(stderr,"native smoke bake dirty %s open=%d modal=%d expected=%d\n",
					label,int(opened),int(modalSeen),int(expectedModal));
				std::fflush(stderr);
				check(!opened && modalSeen && expectedModal &&
					!ObjTypeOpt(obj_timeline,save_id_find(StringType(targetCamera)).ToInt()),
					QString(label)+" did not cancel the expected confirmation");
				checkState(saved,wantedBaked,hc,hp,true,QString(label));
				exactCache();
			};
			if (failure)
			{
				const QByteArray obstacleBytes("owned bake directory obstruction\n");
				check(QDir().mkpath(cacheRoot) && !QFileInfo(cacheDir).exists() && !QFileInfo(cacheDir).isSymLink(),
					"cannot create owned bake collision root");
				QFile obstacle(cacheDir);
				check(obstacle.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
					obstacle.write(obstacleBytes)==obstacleBytes.size(),"cannot create owned bake collision");
				obstacle.close();
				auto blockedCache = [&] {
					check(QFileInfo(cacheDir).isFile() && !QFileInfo(cacheDir).isSymLink() &&
						QFileInfo(cacheDir).canonicalFilePath()==cacheDir && read(cacheDir)==obstacleBytes &&
						QDir(cacheRoot).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).size()==1,
						"native failed bake changed owned obstruction");
					for (const auto& path:paths)
						check(!QFileInfo(path).exists() && !QFileInfo(path).isSymLink() && !file_exists_lib(StringType(path)),
							"native collision unexpectedly produced a frame");
				};
				blockedCache();
				check(smoke_simulation_cache_save(cube->id,StringType(paths[0]),0)==0,
					"native cache writer accepted invalid owned destination");
				auto runtimeExact = [&](const ArrType& before) {
					const ArrType now=smoke_simulation_info(cube->id);
					for (IntType i=0;i<6;++i)
						check(now.Value(i)==before.Value(i),"native failed bake changed runtime density state");
				};
				const ArrType failedRuntime=smoke_simulation_info(cube->id);
				const auto failedCount=global::_app->history_amount,failedPos=global::_app->history_pos;
				bake();
				runtimeExact(failedRuntime);
				const bool failedBaked=cube->smoke_sim_baked>0,failedDirty=global::_app->project_changed>0;
				check(cube->smoke_sim_enabled>0 && !(cube->smoke_sim_live_preview>0),
					"native failed bake changed baked-only configuration");
				const auto failedUpdate=volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id);
				blockedCache();
				check(failedUpdate==0,"native failed baked-only smoke unexpectedly has a cache update");
				checkState(unbaked,failedBaked,failedCount,failedPos,failedDirty,"failed bake");
				std::fprintf(stderr,"native smoke bake collision writer=0 frames=0 baked=%d dirty=%d update=%d\n",
					int(failedBaked),int(failedDirty),int(failedUpdate));
				check(project_save(scope) && !global::_app->project_changed,"native failed bake explicit save failed");
				const QByteArray failedSave=read(source);
				QJsonObject expectedFailed=sourceCube;
				expectedFailed["smoke_sim_baked"]=failedBaked;
				const auto failedRow=row(failedSave,cubeId);
				check(failedRow["smoke_sim_baked"].isBool() && failedRow["smoke_sim_live_preview"].isBool() &&
					failedRow["smoke_sim_enabled"].toBool() && !failedRow["smoke_sim_live_preview"].toBool(),
					"native failed bake serialized baked-only flags missing");
				const bool persistedBaked=failedRow["smoke_sim_baked"].toBool();
				check(row(failedSave,cubeId)==expectedFailed && row(failedSave,sourceCamera)==sourceCameraRow &&
					read(target)==targetBytes,"native failed bake changed unrelated serialized state");
				check(project_load(scope,StringType(source),true),"native failed bake reopen failed");
				cube=select();
				global::_app->timeline_marker=IntType(1);
				const bool reopenedBaked=cube->smoke_sim_baked>0;
				check(reopenedBaked==persistedBaked && cube->smoke_sim_enabled>0 && !(cube->smoke_sim_live_preview>0) &&
					!global::_app->project_changed &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0 &&
					read(source)==failedSave,"native failed bake reopen altered state");
				blockedCache();
				std::fprintf(stderr,"native smoke bake collision persisted=%d reopened=%d frames=0\n",
					int(persistedBaked),int(reopenedBaked));
				check(QFile::remove(cacheDir) && !QFileInfo(cacheDir).exists(),"cannot remove owned bake obstruction");
				check(QDir().mkpath(cacheDir) && QFileInfo(cacheDir).canonicalFilePath()==cacheDir,
					"cannot create owned partial bake cache");
				auto obstacleDirectory = [&](const QString& path) {
					check(!QFileInfo(path).exists() && !QFileInfo(path).isSymLink() && QDir().mkdir(path) &&
						QFileInfo(path).canonicalFilePath()==path,"cannot create owned frame obstruction");
					QFile marker(path+"/owned");
					check(marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
						marker.write(obstacleBytes)==obstacleBytes.size(),"cannot create owned frame marker");
				};
				auto frameObstructionExact = [&](const QString& path) {
					check(QFileInfo(path).isDir() && !QFileInfo(path).isSymLink() &&
						QFileInfo(path).canonicalFilePath()==path && read(path+"/owned")==obstacleBytes &&
						QDir(path).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)==QStringList{"owned"},
						"native failed bake changed frame obstruction");
				};
				auto clearFrameObstruction = [&](const QString& path) {
					frameObstructionExact(path);
					check(QFile::remove(path+"/owned") && QDir().rmdir(path),"cannot remove owned frame obstruction");
				};
				obstacleDirectory(paths[1]);
				const ArrType partialRuntime=smoke_simulation_info(cube->id);
				const auto partialCount=global::_app->history_amount,partialPos=global::_app->history_pos;
				bake();
				runtimeExact(partialRuntime);
				checkState(failedSave,false,partialCount,partialPos,false,"partial first bake");
				check(!QFileInfo(paths[0]).exists() && !QFileInfo(paths[2]).exists() &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0 &&
					QDir(cacheRoot).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)==QStringList{cubeId},
					"native partial bake published incomplete cache");
				clearFrameObstruction(paths[1]);
#ifndef Q_OS_WIN
				const QString linkedTarget=directory.filePath("bake-link-target");
				check(QDir().mkdir(linkedTarget) && QFileInfo(linkedTarget).canonicalFilePath()==linkedTarget,
					"cannot create owned bake link target");
				const QString linkedSentinel=linkedTarget+"/keep";
				QFile sentinel(linkedSentinel);
				check(sentinel.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
					sentinel.write(obstacleBytes)==obstacleBytes.size(),"cannot create owned bake link marker");
				sentinel.close();
				auto rejectLink = [&](const QString& path,const QString& targetPath,const char* label) {
					checkPaths();
					check(path==cacheRoot || path==cacheDir || path==paths[1],"unexpected native bake symlink path");
					check(!QFileInfo(path).exists() && !QFileInfo(path).isSymLink() &&
						QFile::link(targetPath,path) && QFileInfo(path).isSymLink(),"cannot create owned bake symlink");
					auto linkPaths = [&] {
						check(QDir::cleanPath(volume_simulation_bake_cache_directory(
							Scope<obj_timeline>(cube->id),cube->id).QStr())==cacheDir &&
							QFileInfo(path).isSymLink() && QFileInfo(path).symLinkTarget()==targetPath,
							"native deliberate bake symlink path changed");
						for (int frame=0;frame<3;++frame)
						{
							const QString actual=QDir::cleanPath(volume_simulation_bake_cache_path(
								Scope<obj_timeline>(cube->id),cube->id,frame).QStr());
							const QFileInfo info(actual);
							check(actual==paths[frame] && info.isSymLink()==(actual==path) &&
								((actual==path && info.symLinkTarget()==targetPath) || (actual!=path && !info.exists())),
								"native deliberate bake frame symlink or absent frame changed");
						}
					};
					linkPaths();
					const auto before=smoke_simulation_info(cube->id);
					const auto count=global::_app->history_amount,pos=global::_app->history_pos;
					global::_app->timeline_length=IntType(2);
					action_tl_frame_smoke_bake();
					linkPaths();
					runtimeExact(before);
					checkState(failedSave,false,count,pos,false,QString(label));
					check(QFileInfo(path).isSymLink() && QFileInfo(path).symLinkTarget()==targetPath &&
						read(linkedSentinel)==obstacleBytes &&
						QDir(linkedTarget).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)==QStringList{"keep"},
						"native bake followed or changed owned symlink target");
					check(QFile::remove(path) && !QFileInfo(path).isSymLink(),"cannot remove owned bake symlink");
					checkPaths();
					std::fprintf(stderr,"native smoke bake %s rejected exact target and frames\n",label);
				};
				check(QDir().rmdir(cacheDir) && QDir().rmdir(cacheRoot),"cannot remove empty owned partial cache");
				rejectLink(cacheRoot,linkedTarget,"cache root symlink");
				check(QDir().mkdir(cacheRoot),"cannot recreate owned cache root");
				rejectLink(cacheDir,linkedTarget,"cache directory symlink");
				check(QDir().mkdir(cacheDir),"cannot recreate owned cache directory");
				rejectLink(paths[1],linkedSentinel,"cache frame symlink");
				check(QDir(cacheDir).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty() &&
					QDir(cacheRoot).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)==QStringList{cubeId},
					"native bake symlink rejection produced cache files");
				std::fprintf(stderr,"native smoke bake root directory and frame symlinks rejected without target mutation\n");
#endif
				std::fprintf(stderr,"native smoke bake partial frame collision leaves zero frames and runtime exact\n");
				const auto recoveryCount=global::_app->history_amount,recoveryPos=global::_app->history_pos;
				bake();
				readCache();
				checkState(failedSave,true,recoveryCount,recoveryPos,!reopenedBaked,"recovered bake");
				const QImage recoveredAtlas=atlas("bake-collision-recovered");
				check(project_save(scope) && !global::_app->project_changed,"native recovered bake save failed");
				const QByteArray recoveredSave=read(source);
				QJsonObject expectedRecovered=sourceCube;
				expectedRecovered["smoke_sim_baked"]=true;
				check(row(recoveredSave,cubeId)==expectedRecovered && row(recoveredSave,sourceCamera)==sourceCameraRow &&
					read(target)==targetBytes,"native recovered bake changed unrelated serialized state");
				check(project_load(scope,StringType(source),true),"native recovered bake reopen failed");
				cube=select();
				global::_app->timeline_marker=IntType(1);
				check(cube->smoke_sim_baked>0 && atlas("bake-collision-reopened")==recoveredAtlas &&
					!global::_app->project_changed && read(source)==recoveredSave,"native recovered bake atlas/reopen differs");
				exactCache();
				std::fprintf(stderr,"native smoke bake collision recovery frames=3 exact atlas and reopen\n");
				const auto priorCache=cache;
				action_tl_frame_smoke_density(scope,RealType(275),false);
				check(cube->smoke_sim_baked>0 && cube->smoke_sim_density==2.75 &&
					global::_app->project_changed && project_save(scope) && !global::_app->project_changed,
					"native rebake density setup failed");
				const QByteArray changedSave=read(source);
				QJsonObject expectedChanged=expectedRecovered;
				expectedChanged["smoke_sim_density"]=2.75;
				check(row(changedSave,cubeId)==expectedChanged && row(changedSave,sourceCamera)==sourceCameraRow &&
					atlas("rebake-collision-before")==recoveredAtlas,"native prior baked state changed before rebake");
				const QString extra=cacheDir+"/owned-unrelated.bin";
				QFile unrelated(extra);
				check(!QFileInfo(extra).exists() && !QFileInfo(extra).isSymLink() &&
					unrelated.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
					unrelated.write(obstacleBytes)==obstacleBytes.size(),"cannot create owned unrelated cache control");
				unrelated.close();
				const QString later=cacheDir+"/frame_3.vxsmoke";
				obstacleDirectory(later);
				const auto oldRuntime=smoke_simulation_info(cube->id);
				const auto rebakeCount=global::_app->history_amount,rebakePos=global::_app->history_pos;
				global::_app->timeline_length=IntType(3);
				action_tl_frame_smoke_bake();
				runtimeExact(oldRuntime);
				checkState(changedSave,true,rebakeCount,rebakePos,false,"failed rebake");
				for (int frame=0;frame<3;++frame)
					check(QFileInfo(paths[frame]).canonicalFilePath()==paths[frame] &&
						read(paths[frame])==priorCache[frame],"native failed rebake changed prior frame bytes");
				check(read(extra)==obstacleBytes && atlas("rebake-collision-after")==recoveredAtlas &&
					QDir(cacheRoot).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)==QStringList{cubeId},
					"native failed rebake changed prior atlas or unrelated cache control");
				clearFrameObstruction(later);
				std::fprintf(stderr,"native smoke bake failed rebake preserves prior bytes atlas runtime and authored state\n");
				bake();
				checkState(changedSave,true,rebakeCount,rebakePos,false,"successful rebake");
				check(read(extra)==obstacleBytes && QFileInfo(extra).canonicalFilePath()==extra &&
					QFile::remove(extra),"native successful rebake changed unrelated cache control");
				readCache();
				const QImage newAtlas=atlas("rebake-collision-recovered");
				check(cache!=priorCache && newAtlas!=recoveredAtlas,"native successful changed-density rebake did not replace cache");
				check(project_load(scope,StringType(source),true),"native changed-density rebake reopen failed");
				cube=select();
				global::_app->timeline_marker=IntType(1);
				check(cube->smoke_sim_baked>0 && atlas("rebake-collision-reopened")==newAtlas &&
					!global::_app->project_changed && read(source)==changedSave,"native changed-density rebake reopen differed");
				exactCache();
				std::fprintf(stderr,"native smoke bake changed-density retry exact after reopen and unrelated file preserved\n");
				check(!failedBaked && !failedDirty && !persistedBaked && !reopenedBaked,
					"native failed bake incorrectly published baked state");
				std::fprintf(stderr,"native smoke bake write failure leaves unbaked authored state and recovery exact\n");
				project_reset(scope);
				std::fflush(stderr);
				qApp->exit(0);
				return true;
			}
			const auto bakeCount=global::_app->history_amount,bakePos=global::_app->history_pos;
			bake();
			readCache();
			checkState(unbaked,true,bakeCount,bakePos,true,"first bake");
			const QImage bakedAtlas=atlas("baked-first");
			std::fprintf(stderr,"native smoke bake dirty bake flag=1 dirty=1 frames=3\n");
			cancelOpen("bake",unbaked,true,bakeCount,bakePos);
			check(atlas("bake-cancel")==bakedAtlas,"native cancelled open changed baked density");
			check(project_save(scope) && !global::_app->project_changed,"native explicit baked flag save failed");
			QByteArray baked=read(source);
			QJsonObject wantedBaked=sourceCube;
			wantedBaked["smoke_sim_baked"]=true;
			check(row(baked,cubeId)==wantedBaked && row(baked,sourceCamera)==sourceCameraRow &&
				read(target)==targetBytes, "native explicit baked save changed unrelated rows");
			check(project_load(scope,StringType(source),true),"native explicit baked flag reopen failed");
			cube=select();
			check(cube->smoke_sim_baked>0 && atlas("baked-reopen")==bakedAtlas,
				"native explicit baked state not restored");
			exactCache();
			const auto refreshedCount=global::_app->history_amount,refreshedPos=global::_app->history_pos;
			bake();
			checkState(baked,true,refreshedCount,refreshedPos,false,"already-baked refresh");
			exactCache();
			check(atlas("baked-refresh")==bakedAtlas,"native already-baked runtime refresh differed");
			std::fprintf(stderr,"native smoke bake dirty already-baked runtime refresh stayed clean\n");
			auto clearBaked = [&](const char* label, auto action) {
				const auto hc=global::_app->history_amount,hp=global::_app->history_pos;
				check(cube->smoke_sim_baked>0 && smoke_simulation_info(cube->id).Value(4)>0,
					QString(label)+" baked control missing");
				action();
				checkState(baked,false,hc,hp,true,QString(label));
				exactCache();
				check(smoke_simulation_info(cube->id).Value(4)==0 &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0,
					QString(label)+" did not clear baked runtime state");
				std::fprintf(stderr,"native smoke bake dirty %s flag=0 dirty=1 retained frames=3\n",label);
				cancelOpen(label,baked,false,hc,hp);
				check(smoke_simulation_info(cube->id).Value(4)==0 &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0,
					QString(label)+" cancelled open changed cleared runtime state");
				check(project_save(scope) && !global::_app->project_changed,QString(label)+" explicit clear save failed");
				const QByteArray resetBytes=read(source);
				check(row(resetBytes,cubeId)==sourceCube && row(resetBytes,sourceCamera)==sourceCameraRow &&
					read(target)==targetBytes,QString(label)+" explicit clear save changed unrelated rows");
				check(project_load(scope,StringType(source),true),QString(label)+" explicit clear reopen failed");
				cube=select();
				check(!(cube->smoke_sim_baked>0) && !(cube->smoke_sim_live_preview>0) &&
					volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0 &&
					!global::_app->project_changed && read(source)==resetBytes,
					QString(label)+" explicit clear was not preserved on reopening");
				exactCache();
				std::fprintf(stderr,"native smoke bake dirty %s explicit clear saved and reopened\n",label);
				const auto count=global::_app->history_amount,pos=global::_app->history_pos;
				bake();
				checkState(resetBytes,true,count,pos,true,QString(label)+" rebake");
				exactCache();
				check(atlas(QString("rebaked-")+label)==bakedAtlas,QString(label)+" rebake density differed");
				check(project_save(scope) && !global::_app->project_changed &&
					row(read(source),cubeId)==wantedBaked && row(read(source),sourceCamera)==sourceCameraRow &&
					read(target)==targetBytes,QString(label)+" rebake save changed unrelated rows");
				baked=read(source);
			};
			clearBaked("reset",[]{ action_tl_frame_smoke_reset(); });
			clearBaked("free",[]{ action_tl_frame_smoke_bake_free(); });
			action_tl_frame_smoke_enabled(scope,false);
			check(!(cube->smoke_sim_enabled>0) && cube->smoke_sim_baked>0 &&
				global::_app->project_changed && project_save(scope) && !global::_app->project_changed,
				"native disabled latent baked control missing");
			const QByteArray disabled=read(source);
			QJsonObject wantedDisabled=wantedBaked;
			wantedDisabled["smoke_sim_enabled"]=false;
			check(row(disabled,cubeId)==wantedDisabled && row(disabled,sourceCamera)==sourceCameraRow &&
				read(target)==targetBytes, "native disabled baked authored settings differ");
			check(project_load(scope,StringType(source),true),"native disabled latent bake reopen failed");
			cube=select();
			global::_app->timeline_marker=IntType(1);
			check(!(cube->smoke_sim_enabled>0) && cube->smoke_sim_baked>0 && !(cube->smoke_sim_live_preview>0) &&
				volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0 &&
				!global::_app->project_changed && read(source)==disabled,
				"native disabled latent baked state not restored");
			exactCache();
			std::fprintf(stderr,"native smoke bake dirty disabled baked settings saved and reopened\n");
			const auto disabledCount=global::_app->history_amount,disabledPos=global::_app->history_pos;
			action_tl_frame_smoke_reset();
			checkState(disabled,true,disabledCount,disabledPos,false,"disabled reset");
			check(!(cube->smoke_sim_enabled>0),"native disabled reset enabled simulation");
			exactCache();
			action_tl_frame_smoke_bake_free();
			checkState(disabled,false,disabledCount,disabledPos,true,"disabled baked free");
			check(!(cube->smoke_sim_enabled>0) && volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0,
				"native disabled baked free unexpectedly enabled simulation");
			exactCache();
			std::fprintf(stderr,"native smoke bake dirty disabled baked free flag=0 dirty=1 retained frames=3\n");
			cancelOpen("disabled-free",disabled,false,disabledCount,disabledPos);
			check(project_save(scope) && !global::_app->project_changed,"native disabled baked free save failed");
			const QByteArray disabledCleared=read(source);
			QJsonObject wantedCleared=wantedDisabled;
			wantedCleared["smoke_sim_baked"]=false;
			check(row(disabledCleared,cubeId)==wantedCleared && row(disabledCleared,sourceCamera)==sourceCameraRow &&
				read(target)==targetBytes,"native cleared disabled bake serialization differs");
			check(project_load(scope,StringType(source),true),"native cleared disabled bake reopen failed");
			cube=select();
			global::_app->timeline_marker=IntType(1);
			check(!(cube->smoke_sim_enabled>0) && !(cube->smoke_sim_baked>0) &&
				volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0 &&
				!global::_app->project_changed && read(source)==disabledCleared,
				"native cleared disabled bake state not restored");
			exactCache();
			std::fprintf(stderr,"native smoke bake dirty disabled baked free explicit clear saved and reopened\n");
			const auto freeCount=global::_app->history_amount,freePos=global::_app->history_pos;
			const VarType freeLive=cube->smoke_sim_live_preview;
			action_tl_frame_smoke_bake_free();
			auto* cameraObject=ObjTypeOpt(obj_timeline,save_id_find(StringType(sourceCamera)).ToInt());
			check(!(cube->smoke_sim_enabled>0) && !(cube->smoke_sim_baked>0) &&
				cube->smoke_sim_live_preview==freeLive && !(global::_app->project_changed>0) &&
				global::_app->history_amount==freeCount && global::_app->history_pos==freePos &&
				global::_app->project_file==StringType(source) && global::_app->timeline_marker==1 &&
				cube->selected>0 && cameraObject && !(cameraObject->selected>0) &&
				read(source)==disabledCleared && read(target)==targetBytes,
				"native repeated disabled unbaked free changed editor or persisted state");
			exactCache();
			std::fprintf(stderr,"native smoke bake dirty disabled free stayed clean\n");
			auto exactSettings = [&]() {
				check((cube->smoke_sim_emit>0)==sourceCube["smoke_sim_emit"].toBool() &&
					(cube->smoke_sim_live_preview>0)==sourceCube["smoke_sim_live_preview"].toBool() &&
					cube->smoke_sim_density==sourceCube["smoke_sim_density"].toDouble() &&
					cube->smoke_sim_buoyancy==sourceCube["smoke_sim_buoyancy"].toDouble() &&
					cube->smoke_sim_dissipation==sourceCube["smoke_sim_dissipation"].toDouble() &&
					cube->smoke_sim_emission_strength==sourceCube["smoke_sim_emission_strength"].toDouble() &&
					cube->smoke_sim_resolution==IntType(sourceCube["smoke_sim_resolution"].toInt()) &&
					(cube->smoke_sim_affect_simulations>0)==sourceCube["smoke_sim_affect_simulations"].toBool(),
					"native cleared bake altered authored smoke settings");
			};
			exactSettings();
			action_tl_frame_smoke_enabled(scope,true);
			check(cube->smoke_sim_enabled>0,"native cleared bake reenable failed");
			checkState(disabledCleared,false,freeCount,freePos,true,"cleared bake reenable");
			exactSettings();
			check(project_save(scope) && !global::_app->project_changed &&
				row(read(source),cubeId)==sourceCube && row(read(source),sourceCamera)==sourceCameraRow &&
				read(target)==targetBytes,"native cleared bake reenable serialization differs");
			exactCache();
			action_tl_frame_smoke_enabled(scope,false);
			check(!(cube->smoke_sim_enabled>0) && project_save(scope) && !global::_app->project_changed &&
				row(read(source),cubeId)==wantedCleared && row(read(source),sourceCamera)==sourceCameraRow &&
				read(target)==targetBytes,"native cleared bake restored disabled serialization differs");
			check(project_load(scope,StringType(source),true),"native restored cleared bake reopen failed");
			cube=select();
			global::_app->timeline_marker=IntType(1);
			check(!(cube->smoke_sim_enabled>0) && !(cube->smoke_sim_baked>0) &&
				!global::_app->project_changed && volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id)==0,
				"native restored disabled cleared bake state differs");
			exactSettings();
			exactCache();
			std::fprintf(stderr,"native smoke bake clear preserves authored settings through reenable and reopen\n");
			std::fprintf(stderr,"native smoke bake/reset/free preserve authored changes on cancel and reopen; owned cache unchanged\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr,"native smoke bake dirty fixture failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeSmokeBakePathTest()
	{
		static const bool enabled = qEnvironmentVariableIntValue("MINEIMATOR_NATIVE_SMOKE_BAKE_PATH_TEST") == 1;
		static QElapsedTimer deadline;
		static bool done = false;
		if (!enabled)
			return false;
		if (done)
			return true;
		if (!deadline.isValid())
			deadline.start();
		auto check = [](bool condition, const QString& why) {
			if (!condition)
				throw why;
		};
		auto read = [](const QString& path) {
			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				throw QString("cannot read owned smoke bake file: ") + path;
			return file.readAll();
		};
		try
		{
			check(deadline.elapsed() < 90000, "native smoke bake startup timed out");
			if (!global::_app || load_active() || global::mc_res == null_ || global::_app->window_state != "")
				return true;
			auto* mc = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			if (!mc || !mc->ready)
				return true;
			done = true;
			const QString ownedEnv = qEnvironmentVariable("MINEIMATOR_SMOKE_BAKE_OWNED_ROOT");
			QTemporaryDir localRoot;
			check(localRoot.isValid(), "cannot create native smoke bake root");
			const QFileInfo owner(ownedEnv.isEmpty() ? localRoot.path() : ownedEnv);
			check(owner.isDir() && !owner.isSymLink() && !owner.canonicalFilePath().isEmpty() &&
				(ownedEnv.isEmpty() || owner.canonicalFilePath() == QDir::cleanPath(ownedEnv)),
				"smoke bake owned root not canonical");
			const QString root = owner.canonicalFilePath();
			const QString build = QDir::cleanPath(file_directory_get().QStr());
			if (!ownedEnv.isEmpty())
			{
				const QFileInfo buildInfo(build);
				check(build == QDir(root).filePath("build-editor") && buildInfo.isDir() &&
					!buildInfo.isSymLink() && buildInfo.canonicalFilePath() == build,
					"native fallback does not match owned debug build");
			}
			QTemporaryDir directory(root + "/project-XXXXXX");
			check(directory.isValid() && QFileInfo(directory.path()).canonicalFilePath() == directory.path() &&
				directory.path().startsWith(root + "/"), "cannot create fresh owned smoke project");
			const QString project = directory.path();
			const QString file = directory.filePath("baked-volume.miproject");
			ScopeAny scope(global::_app->id);
			popup_close(scope);
			project_reset(scope);
			global::_app->project_folder = StringType(project);
			global::_app->project_file = StringType(file);
			global::_app->project_name = StringType("baked volume");
			const auto before = Object::GetAll(ID_obj_timeline);
			auto* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
			check(bench, "native smoke bake bench missing");
			const VarType oldTab = global::_app->bench_tab, oldPlace = global::_app->setting_place_new;
			const VarType oldShape = bench->shape_type;
			bench->shape_type = e_shape_type_CUBE;
			global::_app->bench_tab = e_bench_tab_SHAPE;
			global::_app->setting_place_new = false;
			action_bench_create(scope, e_bench_button_CREATE);
			global::_app->bench_tab = oldTab;
			global::_app->setting_place_new = oldPlace;
			bench->shape_type = oldShape;
			obj_timeline* cube = nullptr;
			for (IntType id : Object::GetAll(ID_obj_timeline))
				if (!before.contains(id))
					if (auto* tl = ObjTypeOpt(obj_timeline, id); tl && tl->type == e_tl_type_CUBE)
						cube = tl;
			check(cube && cube->project_folder.QStr().isEmpty(), "native shape unexpectedly has project folder");
			const QString sid = cube->save_id.ToStr().QStr();
			check(!sid.isEmpty() && sid != "." && sid != ".." && !sid.contains('/') && !sid.contains('\\'),
				"unexpected native smoke bake save id");
			tl_deselect_all();
			tl_select(ScopeAny(cube->id));
			app_update_tl_edit(scope);
			action_tl_frame_smoke_enabled(scope, true);
			action_tl_frame_smoke_emit(scope, true);
			action_tl_frame_smoke_live_preview(scope, true);
			action_tl_frame_smoke_density(scope, RealType(175), false);
			action_tl_frame_smoke_buoyancy(scope, RealType(75), false);
			action_tl_frame_smoke_dissipation(scope, RealType(85), false);
			check(cube->smoke_sim_enabled > 0 && !(cube->smoke_sim_baked > 0), "native smoke bake authoring failed");
			tl_update_list(scope);
			tl_update_matrix(scope);
			project_update_counts();
			check(project_save(scope), "cannot save ordinary smoke project before bake");
			const QString suffix = "/.mine-imator-volume-cache/" + sid;
			const QString expectedDir = project + suffix;
			const QString fallbackDir = build + suffix;
			check(!QFileInfo(project + "/.mine-imator-volume-cache").exists() &&
				!QFileInfo(project + "/.mine-imator-volume-cache").isSymLink(), "project cache destination not fresh");
			if (!ownedEnv.isEmpty())
				check(!QFileInfo(build + "/.mine-imator-volume-cache").exists() &&
					!QFileInfo(build + "/.mine-imator-volume-cache").isSymLink(), "owned fallback not fresh");
			const StringType savedFolder = global::_app->project_folder;
			global::_app->project_folder = StringType("");
			const QString unsavedDir = QDir::cleanPath(volume_simulation_bake_cache_directory(
				Scope<obj_timeline>(cube->id),cube->id).QStr());
			global::_app->project_folder = savedFolder;
			check(unsavedDir == fallbackDir, "native unsaved smoke fallback changed");
			const QString chosenDir = QDir::cleanPath(volume_simulation_bake_cache_directory(
				Scope<obj_timeline>(cube->id), cube->id).QStr());
			check(chosenDir == expectedDir && chosenDir != fallbackDir && chosenDir.startsWith(root + "/"),
				"native cache destination differs from verified owned project");
			std::array<QString, 3> paths;
			for (int frame = 0; frame < 3; ++frame)
			{
				paths[frame] = QDir::cleanPath(volume_simulation_bake_cache_path(
					Scope<obj_timeline>(cube->id),cube->id,frame).QStr());
				check(paths[frame] == chosenDir + "/frame_" + QString::number(frame) + ".vxsmoke" &&
					!QFileInfo(paths[frame]).exists() && !QFileInfo(paths[frame]).isSymLink(), "unsafe smoke bake frame path");
			}
			global::_app->timeline_length = IntType(2);
			action_tl_frame_smoke_bake();
			check(cube->smoke_sim_baked > 0 && QFileInfo(expectedDir).isDir(),
				"native bake did not create project cache");
			if (!ownedEnv.isEmpty())
				check(!QFileInfo(fallbackDir).exists(), "native bake wrote to owned fallback");
			check(QFileInfo(chosenDir).canonicalFilePath() == chosenDir &&
				QDir(chosenDir).entryList(QDir::Files | QDir::NoDotAndDotDot).size() == 3,
				"native owned cache does not contain exactly three frames");
			std::array<QByteArray, 3> cache;
			for (int frame = 0; frame < 3; ++frame)
			{
				check(QFileInfo(paths[frame]).canonicalFilePath() == paths[frame], "native cache escaped owned root");
				cache[frame] = read(paths[frame]);
				QByteArray index(4, '\0');
				index[0] = char(frame);
				check(cache[frame].size() == 20 + 32 * 32 * 32 && cache[frame].left(4) == "VXSM" &&
					cache[frame].mid(16,4) == index, "native smoke bake frame bytes invalid");
			}
			auto atlas = [&](obj_timeline* tl, const QString& label) {
				global::_app->timeline_marker = IntType(1);
				check(volume_simulation_live_update(Scope<obj_timeline>(tl->id),tl->id) > 0 &&
					smoke_simulation_info(tl->id).Value(4) > 0 && sprite_exists(tl->smoke_sim_surface),
					"native baked density atlas missing");
				const QString imagePath = directory.filePath(label + ".png");
				texture_export(tl->smoke_sim_surface, StringType(imagePath));
				QImage image(imagePath);
				check(!image.isNull(), "cannot read native baked atlas");
				return image.convertToFormat(QImage::Format_RGBA8888);
			};
			const QImage baked = atlas(cube,"baked");
			check(project_save(scope), "cannot save native baked smoke project");
			const QByteArray original = read(file);
			const QJsonDocument document = QJsonDocument::fromJson(original);
			check(document.isObject(), "baked native project is not JSON");
			QJsonObject saved;
			for (const auto& value : document.object()["timelines"].toArray())
				if (value.toObject()["id"].toString() == sid)
					saved = value.toObject();
			check(saved["smoke_sim_baked"].toBool() && saved["smoke_sim_enabled"].toBool(),
				"native baked project did not persist flags");
			check(project_load(scope,StringType(file),true), "native baked smoke reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && cube->type == e_tl_type_CUBE && cube->smoke_sim_baked > 0 &&
				cube->project_folder.QStr().isEmpty() &&
				QDir::cleanPath(volume_simulation_bake_cache_directory(Scope<obj_timeline>(cube->id),cube->id).QStr()) == expectedDir,
				"native bake did not keep project cache path after reopen");
			check(atlas(cube,"reopened") == baked, "native project baked atlas changed");
			for (int frame = 0; frame < 3; ++frame)
				check(read(paths[frame]) == cache[frame], "native bake cache changed on reopening");
			check(QFileInfo(expectedDir).isDir() && read(file) == original, "native bake reopen changed project/source path");
			QString legacyPath;
			if (!ownedEnv.isEmpty())
			{
				const QString legacyBase = build + "/.mine-imator-volume-cache";
				check(build.startsWith(root + "/") && !QFileInfo(legacyBase).exists() &&
					!QFileInfo(legacyBase).isSymLink() && QDir().mkpath(fallbackDir) &&
					QFileInfo(fallbackDir).canonicalFilePath() == fallbackDir,
					"cannot create verified owned legacy cache control");
				legacyPath = fallbackDir + "/frame_1.vxsmoke";
				QFile legacy(legacyPath);
				check(legacy.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
					legacy.write(cache[1]) == cache[1].size(), "cannot write owned legacy cache fixture");
				legacy.close();
				check(QFileInfo(legacyPath).canonicalFilePath() == legacyPath && read(legacyPath) == cache[1],
					"owned legacy cache fixture differs");
			}
			QTemporaryDir second(root + "/project-copy-XXXXXX");
			check(second.isValid() && QFileInfo(second.path()).canonicalFilePath() == second.path() &&
				second.path().startsWith(root + "/") && second.path() != project, "cannot create independent owned project");
			const QString secondFile = second.filePath("copied-volume.miproject");
			QJsonObject secondDoc = document.object();
			QJsonArray secondRows = secondDoc["timelines"].toArray();
			bool edited = false;
			for (int i = 0; i < secondRows.size(); ++i)
			{
				QJsonObject row = secondRows[i].toObject();
				if (row["id"].toString() == sid)
				{
					row["smoke_sim_live_preview"] = false;
					secondRows[i] = row;
					edited = true;
				}
			}
			check(edited, "native copied project shape missing");
			secondDoc["timelines"] = secondRows;
			const QByteArray secondBytes = QJsonDocument(secondDoc).toJson(QJsonDocument::Compact);
			QFile secondOutput(secondFile);
			check(secondOutput.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
				secondOutput.write(secondBytes) == secondBytes.size(), "cannot write owned copied project");
			secondOutput.close();
			check(project_load(scope,StringType(secondFile),true), "native copied baked project reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			const QString secondDir = second.path() + suffix;
			check(cube && cube->smoke_sim_baked > 0 && !(cube->smoke_sim_live_preview > 0) &&
				QDir::cleanPath(volume_simulation_bake_cache_directory(Scope<obj_timeline>(cube->id),cube->id).QStr()) == secondDir &&
				secondDir != expectedDir && secondDir != fallbackDir &&
				!QFileInfo(second.path() + "/.mine-imator-volume-cache").exists() &&
				!QFileInfo(second.path() + "/.mine-imator-volume-cache").isSymLink(),
				"native copied project did not get its own fresh cache path");
			global::_app->timeline_marker = IntType(1);
			check(volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id) == 0 &&
				!sprite_exists(cube->smoke_sim_surface) && read(secondFile) == secondBytes,
				"native copied project read another project's cache or mutated source");
			std::array<QString,3> secondPaths;
			for (int frame = 0; frame < 3; ++frame)
			{
				secondPaths[frame] = QDir::cleanPath(volume_simulation_bake_cache_path(
					Scope<obj_timeline>(cube->id),cube->id,frame).QStr());
				check(secondPaths[frame] == secondDir + "/frame_" + QString::number(frame) + ".vxsmoke" &&
					!QFileInfo(secondPaths[frame]).exists() && !QFileInfo(secondPaths[frame]).isSymLink(),
					"unsafe copied project bake path");
			}
			tl_deselect_all();
			tl_select(ScopeAny(cube->id));
			global::_app->timeline_length = IntType(2);
			action_tl_frame_smoke_bake();
			check(cube->smoke_sim_baked > 0 && QFileInfo(secondDir).canonicalFilePath() == secondDir &&
				atlas(cube,"copied-baked") == baked, "native copied project could not rebake its own exact density");
			for (int frame = 0; frame < 3; ++frame)
				check(QFileInfo(secondPaths[frame]).canonicalFilePath() == secondPaths[frame] &&
					read(secondPaths[frame]) == cache[frame] && read(paths[frame]) == cache[frame],
					"native copied project rebake changed source cache or produced different frame");
			check(read(file) == original && read(secondFile) == secondBytes &&
				(legacyPath.isEmpty() || read(legacyPath) == cache[1]), "native rebake changed project or legacy cache files");
			std::fprintf(stderr,"native smoke bake isolated same-id projects and retained legacy fixture=%d\n",
				int(!legacyPath.isEmpty()));
			std::fprintf(stderr,"native smoke bake verified project-owned frames=3 bytes=%lld atlas=%dx%d\n",
				static_cast<long long>(cache[1].size()),baked.width(),baked.height());
			std::fprintf(stderr,"native smoke bake stores project-owned cache and rebakes copied project independently\n");
			std::fflush(stderr);
			check(project_save(scope), "native same-folder baked save failed");
			const QByteArray sourceBytes = read(secondFile);
			bool allCopied = true, copiedFreshLoad = false;
			for (bool strict : {false, true})
			{
				const QString label = strict ? "strict" : "native";
				check(project_load(scope,StringType(secondFile),true), "native Save As source reopen failed");
				cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
				check(cube && cube->smoke_sim_baked > 0 && !(cube->smoke_sim_live_preview > 0) &&
					atlas(cube,"save-as-source-" + label) == baked, "native Save As source baked atlas differs");
				QTemporaryDir destination(root + "/save-as-" + label + "-XXXXXX");
				check(destination.isValid() && QFileInfo(destination.path()).canonicalFilePath() == destination.path() &&
					destination.path().startsWith(root + "/") && destination.path() != second.path(),
					"native Save As destination not independently owned");
				const QString copiedFile = destination.filePath("saved-volume.miproject");
				const QString copiedDir = destination.path() + suffix;
				const bool loadedSaveFlag = cube->save > 0;
				const QJsonDocument sourceDoc = QJsonDocument::fromJson(sourceBytes);
				bool sourcePersisted = false;
				for (const auto& value : sourceDoc.object()["timelines"].toArray())
					if (value.toObject()["id"].toString() == sid)
						sourcePersisted = value.toObject()["smoke_sim_baked"].toBool();
				check(sourcePersisted && cube->save_id.ToStr().QStr() == sid &&
					QFileInfo(global::_app->project_folder.QStr()).canonicalFilePath() == second.path() &&
					QDir::cleanPath(volume_simulation_bake_cache_directory(
						Scope<obj_timeline>(cube->id),cube->id).QStr()) == secondDir &&
					QDir(secondDir).entryList(QDir::Files | QDir::NoDotAndDotDot).size() == 3,
					"native Save As source is not an actual persisted baked timeline with three owned frames");
				std::fprintf(stderr,"native smoke Save As fresh source strict=%d save=%d persisted_baked=%d\n",
					int(strict),int(loadedSaveFlag),int(sourcePersisted));
				cube->save = false;
				const bool freshSaveFlag = cube->save > 0;
				check(!freshSaveFlag, "native Save As fixture could not clear transient save flag");
				std::fprintf(stderr,"native smoke Save As controlled source strict=%d save=%d persisted_baked=%d\n",
					int(strict),int(freshSaveFlag),int(sourcePersisted));
				std::fflush(stderr);
				check(!QFileInfo(copiedFile).exists() && !QFileInfo(copiedDir).exists() &&
					!QFileInfo(copiedDir).isSymLink(), "native Save As destination is not fresh");
				check(project_save_as_to(scope,StringType(destination.path()),StringType("saved-volume"),
					global::_app->project_author,global::_app->project_description,strict),
					"native Save As baked project operation failed");
				check(global::_app->project_file == StringType(copiedFile) && read(secondFile) == sourceBytes,
					"native Save As changed source project");
				const QByteArray copyBytes = read(copiedFile);
				int copied = 0;
				bool exact = true;
				for (int frame = 0; frame < 3; ++frame)
				{
					const QString path = copiedDir + "/frame_" + QString::number(frame) + ".vxsmoke";
					const QFileInfo info(path);
					if (info.isFile() && !info.isSymLink() && info.canonicalFilePath() == path)
					{
						++copied;
						exact = exact && read(path) == cache[frame];
					}
					check(read(secondPaths[frame]) == cache[frame] && read(paths[frame]) == cache[frame],
						"native Save As changed source bake cache");
				}
				check(project_load(scope,StringType(copiedFile),true), "native Save As copied project reopen failed");
				cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
				check(cube && cube->smoke_sim_baked > 0 && !(cube->smoke_sim_live_preview > 0) &&
					QDir::cleanPath(volume_simulation_bake_cache_directory(Scope<obj_timeline>(cube->id),cube->id).QStr()) == copiedDir,
					"native Save As copy did not preserve baked authored settings and cache path");
				global::_app->timeline_marker = IntType(1);
				const bool active = volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id) > 0 &&
					sprite_exists(cube->smoke_sim_surface);
				bool same = false;
				if (active)
				{
					const QString imagePath = directory.filePath("save-as-destination-" + label + ".png");
					texture_export(cube->smoke_sim_surface,StringType(imagePath));
					QImage image(imagePath);
					check(!image.isNull(), "native Save As destination atlas unreadable");
					same = image.convertToFormat(QImage::Format_RGBA8888) == baked;
				}
				std::fprintf(stderr,"native smoke Save As atlas strict=%d copied=%d cache_exact=%d active=%d atlas_equal=%d\n",
					int(strict),copied,int(exact && copied == 3),int(active),int(same));
				std::fflush(stderr);
				check(read(copiedFile) == copyBytes && read(secondFile) == sourceBytes,
					"native Save As reopened project mutated source or destination");
				const bool copyExact = copied == 3 && exact && active && same;
				allCopied = allCopied && copyExact;
				copiedFreshLoad = copiedFreshLoad || (!freshSaveFlag && sourcePersisted && copyExact);
				check(project_load(scope,StringType(secondFile),true), "native Save As source return failed");
			}
			check(allCopied, "native Save As did not preserve baked smoke cache and density atlas");
			check(copiedFreshLoad, "native Save As did not prove copy of freshly loaded baked timeline with unset save flag");
			const auto verifySource = [&]() {
				check(read(secondFile) == sourceBytes && global::_app->project_file == StringType(secondFile),
					"native Save As failure changed source project");
				for (int frame = 0; frame < 3; ++frame)
					check(read(secondPaths[frame]) == cache[frame] && read(paths[frame]) == cache[frame],
						"native Save As failure changed original bake");
			};
			auto writeNew = [&](const QString& path, const QByteArray& bytes) {
				QFile file(path);
				check(!QFileInfo(path).exists() && !QFileInfo(path).isSymLink() &&
					file.open(QIODevice::WriteOnly | QIODevice::NewOnly) && file.write(bytes) == bytes.size(),
					"cannot create owned smoke Save As control");
				file.close();
			};
			const VarType oldName = global::_app->project_name, oldAuthor = global::_app->project_author,
				oldDescription = global::_app->project_description;
			const StringType oldFolder = global::_app->project_folder, oldLoad = global::load_folder,
				oldSave = global::save_folder;
			const auto verifyMetadata = [&]() {
				verifySource();
				check(global::_app->project_name == oldName && global::_app->project_author == oldAuthor &&
					global::_app->project_description == oldDescription && global::_app->project_folder == oldFolder &&
					global::load_folder == oldLoad && global::save_folder == oldSave,
					"native Save As failure changed metadata or folder context");
			};
			auto attempt = [&](const QString& folder, bool strict) {
				return project_save_as_to(scope,StringType(folder),StringType("saved-volume"),
					StringType("different author"),StringType("different description"),strict);
			};
			for (bool strict : {false, true})
			{
				QTemporaryDir collision(root + "/save-as-collision-XXXXXX");
				check(collision.isValid(), "cannot create owned collision fixture");
				const QString target = collision.path() + suffix;
				check(QDir().mkpath(target) && QFileInfo(target).canonicalFilePath() == target,
					"cannot create owned collision cache");
				const QString sentinel = target + "/frame_1.vxsmoke";
				writeNew(sentinel,QByteArray("unrelated destination bytes"));
				check(!attempt(collision.path(),strict), "native Save As accepted existing target bake cache");
				verifyMetadata();
				check(read(sentinel) == "unrelated destination bytes" &&
					QDir(target).entryList(QDir::Files | QDir::NoDotAndDotDot).size() == 1 &&
					!QFileInfo(collision.filePath("saved-volume.miproject")).exists(),
					"native Save As overwrote or extended existing cache");

				QTemporaryDir writeFailure(root + "/save-as-write-failure-XXXXXX");
				check(writeFailure.isValid(), "cannot create owned write-failure fixture");
				const QString blocked = writeFailure.filePath("saved-volume.miproject");
				const QString unrelated = writeFailure.filePath(".mine-imator-volume-cache/unrelated");
				check(QDir().mkdir(blocked) && QDir().mkpath(unrelated), "cannot create owned failure controls");
				const QString keep = unrelated + "/keep";
				writeNew(keep,QByteArray("keep"));
				check(!attempt(writeFailure.path(),strict), "native Save As accepted project write failure");
				verifyMetadata();
				check(QFileInfo(blocked).isDir() && read(keep) == "keep" &&
					!QFileInfo(writeFailure.path() + suffix).exists(),
					"native Save As rollback left cache or removed unrelated destination files");
			}
#ifndef Q_OS_WIN
			QTemporaryDir linked(root + "/save-as-symlink-XXXXXX");
			QTemporaryDir linkTarget(root + "/save-as-symlink-target-XXXXXX");
			check(linked.isValid() && linkTarget.isValid(), "cannot create owned symlink controls");
			const QString linkedRoot = linked.filePath(".mine-imator-volume-cache");
			const QString linkSentinel = linkTarget.filePath("keep");
			writeNew(linkSentinel,QByteArray("keep"));
			check(QFile::link(linkTarget.path(),linkedRoot) && QFileInfo(linkedRoot).isSymLink(),
				"cannot create owned destination cache link");
			check(!attempt(linked.path(),true), "native Save As followed destination cache link");
			verifyMetadata();
			check(read(linkSentinel) == "keep" && QDir(linkTarget.path()).entryList(QDir::AllEntries |
				QDir::NoDotAndDotDot).size() == 1 && QFileInfo(linkedRoot).isSymLink(),
				"native Save As changed symlink target");
			const QString sourceLink = secondDir + "/frame_3.vxsmoke";
			check(QFile::link(paths[1],sourceLink) && QFileInfo(sourceLink).isSymLink(),
				"cannot create owned source frame link");
			QTemporaryDir sourceLinked(root + "/save-as-source-link-XXXXXX");
			check(sourceLinked.isValid() && !attempt(sourceLinked.path(),true),
				"native Save As followed source frame link");
			verifyMetadata();
			check(QFileInfo(sourceLink).isSymLink() && read(paths[1]) == cache[1] &&
				!QFileInfo(sourceLinked.path() + suffix).exists() && QFile::remove(sourceLink),
				"native source link rollback changed owned source or destination");
#endif
			const QString malformed = secondDir + "/frame_3.vxsmoke";
			writeNew(malformed,QByteArray("VXSM"));
			QTemporaryDir corrupt(root + "/save-as-corrupt-XXXXXX");
			check(corrupt.isValid() && !attempt(corrupt.path(),true), "native Save As accepted malformed source frame");
			verifyMetadata();
			check(read(malformed) == "VXSM" && !QFileInfo(corrupt.path() + suffix).exists() &&
				!QFileInfo(corrupt.filePath("saved-volume.miproject")).exists(),
				"native Save As malformed-source rollback failed");
			check(QFile::remove(malformed), "cannot remove owned malformed source control");

			const QString ignored = secondDir + "/notes.txt";
			writeNew(ignored,QByteArray("not a bake"));
			const QString orphan = second.path() + "/.mine-imator-volume-cache/orphan";
			check(QDir().mkdir(orphan), "cannot create owned orphan cache");
			writeNew(orphan + "/frame_1.vxsmoke",cache[1]);
			QTemporaryDir partialSource(root + "/save-as-partial-source-XXXXXX");
			check(partialSource.isValid() && attempt(partialSource.path(),true), "native Save As control copy failed");
			const QString partialFile = partialSource.filePath("saved-volume.miproject");
			const QString partialDir = partialSource.path() + suffix;
			check(!QFileInfo(partialDir + "/notes.txt").exists() &&
				!QFileInfo(partialSource.path() + "/.mine-imator-volume-cache/orphan").exists() &&
				read(ignored) == "not a bake" && read(orphan + "/frame_1.vxsmoke") == cache[1],
				"native Save As copied or changed unrelated source data");
			check(QFile::remove(partialDir + "/frame_2.vxsmoke"), "cannot remove owned partial cache frame");
			check(project_load(scope,StringType(partialFile),true), "native partial cache reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && atlas(cube,"partial-before") == baked, "native available partial atlas differs");
			QTemporaryDir partialDestination(root + "/save-as-partial-destination-XXXXXX");
			check(partialDestination.isValid() && attempt(partialDestination.path(),false), "native partial Save As failed");
			const QString partialCopyDir = partialDestination.path() + suffix;
			check(read(partialCopyDir + "/frame_0.vxsmoke") == cache[0] &&
				read(partialCopyDir + "/frame_1.vxsmoke") == cache[1] &&
				!QFileInfo(partialCopyDir + "/frame_2.vxsmoke").exists() &&
				!QFileInfo(partialDir + "/frame_2.vxsmoke").exists(),
				"native partial Save As regenerated or omitted available frames");
			check(project_load(scope,StringType(partialDestination.filePath("saved-volume.miproject")),true),
				"native partial Save As copy reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && atlas(cube,"partial-after") == baked, "native copied partial atlas differs");
			auto smokeRow = [&](const QByteArray& bytes) {
				const auto doc = QJsonDocument::fromJson(bytes);
				for (const auto& value : doc.object()["timelines"].toArray())
					if (value.toObject()["id"].toString() == sid)
						return value.toObject();
				return QJsonObject();
			};
			const QString latentSourceFile = partialDestination.filePath("saved-volume.miproject");
			const QJsonObject activeRow = smokeRow(read(latentSourceFile));
			tl_deselect_all();
			tl_select(ScopeAny(cube->id));
			app_update_tl_edit(scope);
			action_tl_frame_smoke_enabled(scope,false);
			std::fprintf(stderr,"native latent bake disabled enabled=%d baked=%d live=%d changed=%d\n",
				int(cube->smoke_sim_enabled > 0),int(cube->smoke_sim_baked > 0),
				int(cube->smoke_sim_live_preview > 0),int(global::_app->project_changed > 0));
			std::fflush(stderr);
			check(!(cube->smoke_sim_enabled > 0) && cube->smoke_sim_baked > 0 &&
				!(cube->smoke_sim_live_preview > 0) && global::_app->project_changed > 0 &&
				volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id) == 0 &&
				project_save(scope), "native disable retained bake but could not save");
			const QByteArray latentBytes = read(latentSourceFile);
			const QJsonObject latentRow = smokeRow(latentBytes);
			const QStringList smokeKeys = {"smoke_sim_enabled","smoke_sim_emit","smoke_sim_live_preview",
				"smoke_sim_density","smoke_sim_buoyancy","smoke_sim_dissipation","smoke_sim_emission_strength",
				"smoke_sim_resolution","smoke_sim_baked","smoke_sim_affect_simulations"};
			std::fprintf(stderr,"native latent source JSON enabled_present=%d baked_present=%d enabled=%d baked=%d\n",
				int(latentRow.contains("smoke_sim_enabled")),int(latentRow.contains("smoke_sim_baked")),
				int(latentRow["smoke_sim_enabled"].toBool()),int(latentRow["smoke_sim_baked"].toBool()));
			std::fflush(stderr);
			check(activeRow["smoke_sim_enabled"].toBool() && activeRow["smoke_sim_baked"].toBool() &&
				latentRow["smoke_sim_enabled"].isBool() && !latentRow["smoke_sim_enabled"].toBool() &&
				latentRow["smoke_sim_baked"].toBool(), "native latent source save dropped flags");
			for (const auto& key : smokeKeys)
				check(activeRow.contains(key) && latentRow.contains(key) &&
					(key == "smoke_sim_enabled" || activeRow[key] == latentRow[key]),
					"native latent source save changed smoke parameter: " + key);
			QTemporaryDir latent(root + "/save-as-latent-baked-XXXXXX");
			check(latent.isValid() && attempt(latent.path(),true), "native latent bake Save As failed");
			const QString latentFile = latent.filePath("saved-volume.miproject");
			const QString latentDir = latent.path() + suffix;
			check(read(latentDir + "/frame_0.vxsmoke") == cache[0] &&
				read(latentDir + "/frame_1.vxsmoke") == cache[1] &&
				!QFileInfo(latentDir + "/frame_2.vxsmoke").exists() &&
				read(partialDestination.filePath("saved-volume.miproject")) == latentBytes,
				"native latent Save As lost cache or changed source");
			const QByteArray latentCopyBytes = read(latentFile);
			const QJsonObject copiedLatentRow = smokeRow(latentCopyBytes);
			std::fprintf(stderr,"native latent copy JSON enabled_present=%d baked_present=%d enabled=%d baked=%d\n",
				int(copiedLatentRow.contains("smoke_sim_enabled")),int(copiedLatentRow.contains("smoke_sim_baked")),
				int(copiedLatentRow["smoke_sim_enabled"].toBool()),int(copiedLatentRow["smoke_sim_baked"].toBool()));
			std::fflush(stderr);
			for (const auto& key : smokeKeys)
				check(copiedLatentRow.contains(key) && copiedLatentRow[key] == latentRow[key],
					"native latent Save As changed smoke parameter: " + key);
			check(project_load(scope,StringType(latentFile),true), "native latent Save As reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube, "native latent Save As did not reopen timeline");
			std::fprintf(stderr,"native latent reopened enabled=%d baked=%d live=%d\n",
				int(cube->smoke_sim_enabled > 0),int(cube->smoke_sim_baked > 0),int(cube->smoke_sim_live_preview > 0));
			std::fflush(stderr);
			check(!(cube->smoke_sim_enabled > 0) && cube->smoke_sim_baked > 0 &&
				!(cube->smoke_sim_live_preview > 0) &&
				volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id) == 0,
				"native latent bake settings changed");
			auto selectCube = [&]() {
				tl_deselect_all();
				tl_select(ScopeAny(cube->id));
				app_update_tl_edit(scope);
			};
			selectCube();
			action_tl_frame_smoke_reset();
			check(cube->smoke_sim_baked > 0 && !(global::_app->project_changed > 0),
				"native disabled reset unexpectedly changed bake");
			action_tl_frame_smoke_enabled(scope,true);
			check(cube->smoke_sim_enabled > 0 && cube->smoke_sim_baked > 0 &&
				atlas(cube,"latent-reenabled") == baked, "native latent reenabled bake atlas differs");
			check(project_save(scope), "native reenabled save failed");
			action_tl_frame_smoke_reset();
			check(!(cube->smoke_sim_baked > 0) && global::_app->project_changed > 0 &&
				project_save(scope), "native enabled reset did not dirty and save");
			check(smokeRow(read(latentFile))["smoke_sim_enabled"].toBool() &&
				!smokeRow(read(latentFile))["smoke_sim_baked"].toBool(),
				"native enabled reset did not persist cleared baked flag");
			check(project_load(scope,StringType(latentFile),true), "native enabled reset reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && cube->smoke_sim_enabled > 0 && !(cube->smoke_sim_baked > 0),
				"native enabled reset lost flag after reopen");

			check(project_load(scope,StringType(latentSourceFile),true), "native disabled bake source reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && !(cube->smoke_sim_enabled > 0) && cube->smoke_sim_baked > 0 &&
				!(global::_app->project_changed > 0), "native disabled bake source not clean");
			selectCube();
			action_tl_frame_smoke_bake_free();
			check(!(cube->smoke_sim_baked > 0) && global::_app->project_changed > 0 &&
				read(latentSourceFile) == latentBytes && project_save(scope),
				"native disabled bake free did not dirty and explicitly save");
			const QByteArray freedBytes = read(latentSourceFile);
			const QJsonObject freed = smokeRow(freedBytes);
			QJsonObject expectedFreed = latentRow;
			expectedFreed["smoke_sim_baked"] = false;
			auto exactSmokeRow = [&](const QJsonObject& actual, const QJsonObject& expected) {
				for (const auto& key : smokeKeys)
					check(actual.contains(key) && expected.contains(key) && actual[key] == expected[key],
						"native retained smoke serialization differs: " + key);
			};
			exactSmokeRow(freed,expectedFreed);
			auto exactRuntimeSettings = [&]() {
				check(cube && (cube->smoke_sim_emit > 0) == freed["smoke_sim_emit"].toBool() &&
					(cube->smoke_sim_live_preview > 0) == freed["smoke_sim_live_preview"].toBool() &&
					cube->smoke_sim_density == freed["smoke_sim_density"].toDouble() &&
					cube->smoke_sim_buoyancy == freed["smoke_sim_buoyancy"].toDouble() &&
					cube->smoke_sim_dissipation == freed["smoke_sim_dissipation"].toDouble() &&
					cube->smoke_sim_emission_strength == freed["smoke_sim_emission_strength"].toDouble() &&
					cube->smoke_sim_resolution == IntType(freed["smoke_sim_resolution"].toInt()) &&
					(cube->smoke_sim_affect_simulations > 0) == freed["smoke_sim_affect_simulations"].toBool(),
					"native freed bake altered authored settings");
			};
			auto exactOwnedCache = [&]() {
				check(read(latentDir + "/frame_0.vxsmoke") == cache[0] &&
					read(latentDir + "/frame_1.vxsmoke") == cache[1] &&
					read(partialCopyDir + "/frame_0.vxsmoke") == cache[0] &&
					read(partialCopyDir + "/frame_1.vxsmoke") == cache[1] &&
					!QFileInfo(latentDir + "/frame_2.vxsmoke").exists() &&
					!QFileInfo(partialCopyDir + "/frame_2.vxsmoke").exists(),
					"native freed bake modified authored cache");
			};
			check(project_load(scope,StringType(latentSourceFile),true), "native freed disabled bake reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && !(cube->smoke_sim_enabled > 0) && !(cube->smoke_sim_baked > 0) &&
				!(global::_app->project_changed > 0) &&
				volume_simulation_live_update(Scope<obj_timeline>(cube->id),cube->id) == 0 &&
				read(latentSourceFile) == freedBytes, "native disabled cleared baked flag did not reopen");
			exactRuntimeSettings();
			selectCube();
			action_tl_frame_smoke_bake_free();
			check(!(global::_app->project_changed > 0) && read(latentSourceFile) == freedBytes,
				"native unchanged free dirtied project or modified source");
			exactRuntimeSettings();
			exactOwnedCache();
			action_tl_frame_smoke_enabled(scope,true);
			check(cube->smoke_sim_enabled > 0 && !(cube->smoke_sim_baked > 0) &&
				global::_app->project_changed > 0, "native cleared bake reenable changed flags");
			exactRuntimeSettings();
			check(project_save(scope) && !(global::_app->project_changed > 0), "native freed bake reenable save failed");
			QJsonObject expectedReenabled = expectedFreed;
			expectedReenabled["smoke_sim_enabled"] = true;
			const QByteArray reenabledBytes = read(latentSourceFile);
			exactSmokeRow(smokeRow(reenabledBytes),expectedReenabled);
			check(project_load(scope,StringType(latentSourceFile),true), "native freed bake reenable reopen failed");
			cube = ObjTypeOpt(obj_timeline,save_id_find(StringType(sid)).ToInt());
			check(cube && cube->smoke_sim_enabled > 0 && !(cube->smoke_sim_baked > 0) &&
				!(global::_app->project_changed > 0) && read(latentSourceFile) == reenabledBytes,
				"native reenabled unbaked settings did not reopen");
			exactRuntimeSettings();
			exactOwnedCache();
			selectCube();
			action_tl_frame_smoke_enabled(scope,false);
			check(!(cube->smoke_sim_enabled > 0) && project_save(scope) &&
				!(global::_app->project_changed > 0), "native reenabled bake restore disabled save failed");
			exactSmokeRow(smokeRow(read(latentSourceFile)),expectedFreed);
			exactRuntimeSettings();
			exactOwnedCache();
			std::fprintf(stderr,"native Save As freed disabled smoke settings retained through reenable and reopen\n");
			std::fprintf(stderr,"native latent bake save, reenable, reset and free controls passed\n");
			std::fflush(stderr);
			check(project_load(scope,StringType(secondFile),true), "native source reopen failed after partial test");
			verifySource();
			check(project_save_as_to(scope,StringType(second.path() + "/."),oldName,oldAuthor,oldDescription,true),
				"native canonical same-folder Save As unexpectedly copied cache");
			check(read(ignored) == "not a bake" && read(orphan + "/frame_1.vxsmoke") == cache[1],
				"native same-folder Save As changed unrelated source data");
			for (int frame = 0; frame < 3; ++frame)
				check(read(secondPaths[frame]) == cache[frame], "native same-folder Save As changed cache bytes");
			std::fprintf(stderr,"native smoke Save As failure rollback, partial cache and same-folder controls passed\n");
			std::fprintf(stderr,"native smoke Save As preserves actual baked atlas in both modes\n");
			std::fflush(stderr);
			qApp->exit(0);
		}
		catch (const QString& error)
		{
			done = true;
			std::fprintf(stderr,"native smoke bake path fixture failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
		return true;
	}

	static void RunNativeAuthoredPotExportProbe()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_POT_EXPORT_ROOT");
		static bool done = false;
		if (done || root.isEmpty() || !QFileInfo::exists(root + "/request"))
			return;
		done = true;
		try
		{
			if (!global::_app)
				throw QString("editor unavailable");
			obj_timeline* scenery = nullptr;
			List* timelines = FindList(global::_app->project_timeline_list);
			if (!timelines)
				throw QString("no project timelines");
			for (const auto& entry : timelines->vec)
			{
				obj_timeline* tl = ObjTypeOpt(obj_timeline, entry.value.ToInt());
				if (tl && tl->type == e_tl_type_SCENERY)
				{
					if (scenery)
						throw QString("expected one authored scenery root");
					scenery = tl;
				}
			}
			if (!scenery)
				throw QString("missing authored scenery");
			const QString path = root + "/authored.schem";
			if (QFileInfo::exists(path))
				throw QString("authored fixture output already exists");
			SchematicExport exportFile(scenery);
			exportFile.Save(path);
			if (!QFileInfo::exists(path) || QFileInfo(path).size() <= 0)
				throw QString("authored export did not create output");
			QFile complete(root + "/complete");
			if (!complete.open(QIODevice::WriteOnly) || complete.write("ok\n") != 3)
				throw QString("cannot write completion marker");
			complete.close();
			std::fprintf(stderr, "native authored scenery pot schematic exported\n");
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native authored scenery export fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
	}

	static void RunNativeLegacySkinMapProbe()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_LEGACY_SKIN_ROOT");
		if (root.isEmpty() || !global::_app || load_active() || global::_app->window_state!="")
			return;
		const QDir directory(root);
		try
		{
			for (const char* pack:{"legacy","modern","squareblank"})
			for (const char* phase:{"cold","reopen"})
			{
				const QString label=QString(pack)+"-"+phase;
				const QString report=directory.filePath(label+".json");
				if (!QFileInfo::exists(directory.filePath(label+".request")) || QFileInfo::exists(report))
					continue;
				obj_resource* resource=nullptr;
				QFile request(directory.filePath(label+".request"));
				if (!request.open(QIODevice::ReadOnly)) throw QString("cannot read native skin request");
				const auto identity=QJsonDocument::fromJson(request.readAll()).object();
				const QString filename=identity["pack_filename"].toString(), packId=identity["pack_id"].toString(),
					skinFilename=identity["skin_filename"].toString(), skinId=identity["skin_id"].toString();
				if (filename.isEmpty() || packId.isEmpty() || skinFilename.isEmpty() || skinId.isEmpty() ||
					QFileInfo(filename).fileName()!=filename || QFileInfo(skinFilename).fileName()!=skinFilename ||
					filename.contains('\\') || skinFilename.contains('\\'))
					throw QString("invalid native skin resource identities");
				for (IntType id:Object::GetAll(ID_obj_resource))
				{
					auto* candidate=ObjTypeOpt(obj_resource,id);
					if (candidate && candidate->type==e_res_type_PACK && candidate->filename.ToStr().QStr()==filename && candidate->save_id.ToStr().QStr()==packId)
					{
						if (resource) throw QString("duplicate legacy skin fixture pack");
						resource=candidate;
					}
				}
				if (!resource || !resource->ready) continue;
				obj_resource* skin=nullptr;
				for (IntType id:Object::GetAll(ID_obj_resource))
				{
					auto* candidate=ObjTypeOpt(obj_resource,id);
					if (candidate && candidate->type==e_res_type_SKIN && candidate->filename.ToStr().QStr()==skinFilename && candidate->save_id.ToStr().QStr()==skinId)
					{
						if (skin) throw QString("duplicate native standalone skin");
						skin=candidate;
					}
				}
				if (!skin || !skin->ready) continue;
				if (!(skin->player_skin>0)) throw QString("standalone native player_skin conversion not authored");
				const bool legacy=QString(pack)=="legacy";
				const bool squareblank=QString(pack)=="squareblank";
				QImage input(directory.filePath(QString(pack)+".png"));
				input=input.convertToFormat(QImage::Format_RGBA8888);
				if (input.size()!=QSize(64,legacy?32:64)) throw QString("invalid fixture skin source");
				QImage expected(64,64,QImage::Format_RGBA8888);
				expected.fill(Qt::transparent);
				for (int y=0;y<input.height();++y)
					for (int x=0;x<64;++x) expected.setPixelColor(x,y,input.pixelColor(x,y));
				const QImage unconverted=expected.copy();
				if (legacy || squareblank)
				{
					const int rects[][6]={
						{28,52,0,20,4,12},{24,52,4,20,4,12},{20,52,8,20,4,12},{32,52,12,20,4,12},
						{24,48,4,16,4,4},{28,48,8,16,4,4},
						{44,52,40,20,4,12},{40,52,44,20,4,12},{36,52,48,20,4,12},{48,52,52,20,4,12},
						{40,48,44,16,4,4},{44,48,48,16,4,4}};
					for (const auto& rect:rects)
						for (int y=0;y<rect[5];++y)
							for (int x=0;x<rect[4];++x)
								expected.setPixelColor(rect[0]-1-x,rect[1]+y,input.pixelColor(rect[2]+x,rect[3]+y));
				}
				QJsonObject result{{"pack",filename},{"phase",QString(phase)},{"save_id",resource->save_id.ToStr().QStr()},
					{"cache",bool(resource->pack_cache_loaded)},{"skin_id",skin->save_id.ToStr().QStr()},{"skin",skinFilename}};
				const IntType maps[]={resource->model_texture_map,resource->model_texture_material_map,resource->model_texture_normal_map};
				const char* names[]={"diffuse","material","normal","standalone","ordinary"};
				IntType ids[5];
				for (int k=0;k<5;++k)
				{
					const IntType id=k==3?IntType(skin->model_texture):
						k==4?DsMap(maps[0]).Value(StringType("entity/zombie/zombie")).ToInt():
						DsMap(maps[k]).Value(StringType("entity/player/wide/steve")).ToInt();
					ids[k]=id;
					const QImage& oracle=(k==4 || (squareblank && k<3))?unconverted:expected;
					if (!sprite_exists(id)) throw QString("native legacy skin map missing: ")+names[k];
					const QString path=directory.filePath(label+"-"+names[k]+".png");
					if (QFileInfo::exists(path)) throw QString("native skin output already exists: ")+path;
					texture_export(id,StringType(path));
					QImage image(path);
					image=image.convertToFormat(QImage::Format_RGBA8888);
					if (image.isNull()) throw QString("native skin output unreadable");
					int mismatch=0,lower=0,lowerMismatch=0;
					if (image.size()!=oracle.size()) mismatch=lowerMismatch=-1;
					else for (int y=0;y<64;++y)
						for (int x=0;x<64;++x)
						{
							const bool differs=image.pixelColor(x,y)!=oracle.pixelColor(x,y);
							if (differs) ++mismatch;
							if (y>=32)
							{
								if (image.pixelColor(x,y).alpha()>0) ++lower;
								if (differs) ++lowerMismatch;
							}
						}
					result[QString(names[k])]=QJsonObject{{"width",image.width()},{"height",image.height()},
						{"mismatch",mismatch},{"lower_nonzero",lower},{"lower_mismatch",lowerMismatch}};
				}
				result["shared_pack_maps"]=ids[0]==ids[1] && ids[0]==ids[2];
				result["ordinary_shared_with_pack"]=ids[0]==ids[4];
				QFile out(report);
				const QByteArray bytes=QJsonDocument(result).toJson(QJsonDocument::Compact);
				if (!out.open(QIODevice::WriteOnly) || out.write(bytes)!=bytes.size())
					throw QString("cannot write native skin report");
				out.close();
				std::fprintf(stderr,"native legacy skin map case %s %s\n",qPrintable(label),bytes.constData());
				std::fflush(stderr);
			}
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native legacy skin map fixture failed: %s\n",qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
	}

	static void RunNativeTrimPaletteProbe()
	{
		static const QString root = qEnvironmentVariable("MINEIMATOR_NATIVE_TRIM_PALETTE_ROOT");
		if (root.isEmpty() || !global::_app || load_active() || global::_app->window_state != "")
			return;
		const QDir directory(root);
		const char* packs[] = {"control", "legacy", "modern", "both"};
		const char* phases[] = {"cold", "reopen", "warm"};
		try
		{
			for (const char* pack : packs)
			for (const char* phase : phases)
			{
				const QString label = QString(pack) + "-" + phase;
				const QString report = directory.filePath(label + ".json");
				if (!QFileInfo::exists(directory.filePath(label + ".request")) || QFileInfo::exists(report))
					continue;
				const QString filename = QString(pack) + ".zip";
				obj_resource* resource = nullptr;
				for (IntType id : Object::GetAll(ID_obj_resource))
				{
					auto* candidate = ObjTypeOpt(obj_resource, id);
					if (candidate && candidate->type == e_res_type_PACK && candidate->filename.ToStr().QStr() == filename)
					{
						if (resource)
							throw QString("duplicate native trim fixture pack");
						resource = candidate;
					}
				}
				if (!resource || !resource->ready)
					continue;
				auto exportImage = [&](IntType id, const QString& suffix)
				{
					if (!sprite_exists(id))
						throw QString("native trim texture missing: ") + suffix;
					const QString path = directory.filePath(label + "-" + suffix + ".png");
					if (QFileInfo::exists(path))
						throw QString("native trim fixture output exists: ") + path;
					texture_export(id, StringType(path));
					QImage image(path);
					if (image.isNull())
						throw QString("cannot read native trim fixture image: ") + path;
					return image.convertToFormat(QImage::Format_RGBA8888);
				};
				auto palette = [&](const char* key, const QString& suffix)
				{
					const auto image = exportImage(DsMap(resource->model_texture_map).Value(StringType(key)).ToInt(), suffix);
					if (image.size() != QSize(8, 8))
						throw QString("unexpected native square armor palette dimension: %1x%2").arg(image.width()).arg(image.height());
					QJsonArray pixels;
					for (int x = 0; x < 8; ++x)
						pixels.append(qint64(image.pixelColor(x, 0).rgba()));
					for (int y = 1; y < 8; ++y)
					for (int x = 0; x < 8; ++x)
						if (image.pixelColor(x, y).rgba() != 0)
							throw QString("native armor palette padding is not transparent");
					return pixels;
				};
				QFile midata(global::load_assets_file.QStr());
				if (!midata.open(QIODevice::ReadOnly)) throw QString("native trim asset identity unavailable");
				QJsonObject result{{"pack", filename}, {"cache", bool(resource->pack_cache_loaded)},
					{"format", int(resource->pack_format.ToInt())},
					{"cache_path",QDir::cleanPath((packcache_directory+resource->filename.ToStr()+StringType(".packcache")).QStr())},
					{"assets_version",global::_app->setting_minecraft_assets_version.ToStr().QStr()},
					{"midata_sha256",QString::fromLatin1(QCryptographicHash::hash(midata.readAll(),QCryptographicHash::Sha256).toHex())}};
				result["base"] = palette("palettes/trim_base", "base");
				result["gold"] = palette("palettes/trim/gold", "gold");
				ArrType armor = ArrType::From({StringType("iron"), c_white, StringType("sentry"), StringType("gold"),
					StringType("none"), c_white, StringType("none"), StringType("none"),
					StringType("none"), c_white, StringType("none"), StringType("none"),
					StringType("none"), c_white, StringType("none"), StringType("none")});
				const VarType previousShader = global::render_shader_obj;
				ArrType skins = minecraft_update_armor_generate(StringType("armor"), armor, resource->id);
				try
				{
					const auto image = exportImage(skins.Value(0).ToInt(), "armor");
					result["armor_size"] = QJsonArray{image.width(), image.height()};
				}
				catch (const QString&)
				{
					for (IntType i = 0; i < skins.Size(); ++i)
						if (skins.Value(i) != null_)
							texture_free(skins.Value(i));
					global::render_shader_obj = previousShader;
					throw;
				}
				for (IntType i = 0; i < skins.Size(); ++i)
					if (skins.Value(i) != null_)
						texture_free(skins.Value(i));
				global::render_shader_obj = previousShader;
				QFile file(report);
				const QByteArray bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
				if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
					throw QString("cannot write native trim report");
				file.close();
				std::fprintf(stderr, "native armor palette case %s %s\n", qPrintable(label), bytes.constData());
				std::fflush(stderr);
			}
		}
		catch (const QString& error)
		{
			std::fprintf(stderr, "native trim palette fixture failed: %s\n", qPrintable(error));
			std::fflush(stderr);
			qApp->exit(1);
		}
	}

	static bool RunNativeScenerySelectionLifecycleTest()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_SCENERY_SELECTION_ROOT");
		static QElapsedTimer deadline;
		static int phase=0, mode=0, historyBefore=0;
		static QString source, file, rootId, partId, selectedId;
		static QByteArray sourceBytes;
		if (root.isEmpty()) return false;
		if (phase<0) return true;
		if (!deadline.isValid()) deadline.start();
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		auto bytes=[](const QString& path) {
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) throw QString("cannot read owned scenery fixture: ")+path;
			return f.readAll();
		};
		auto sid=[](const auto* obj) { return obj->save_id.ToStr().QStr(); };
		auto live=[](const QString& id) { return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt()); };
		try
		{
			check(deadline.elapsed()<120000,"native scenery selection timeout");
			if (!global::_app || !Region::loader || global::mc_res==null_ || !World::preview) return true;
			auto* app=global::_app;
			const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready) return true;
			const char* label=mode==0?"sync-selected":(mode==1?"async-unrelated":"async-selected");
			const bool async=mode!=0, unrelated=mode==1;
			const auto* popup=ObjTypeOpt(obj_popup,app->popup_current);
			const auto* loadPopup=ObjTypeOpt(obj_popup,app->popup_loading);
			const IntType queued=ds_priority_size(global::load_queue);
			if (load_active() || queued>0 || app->popup_current==app->popup_loading ||
				(popup && popup->block>0) || app->window_state!="" || app->window_busy!="")
			{
				static int waitingMode=-1,waitingPhase=-1;
				static qint64 lastWait=-5000;
				const auto elapsed=deadline.elapsed();
				if (waitingMode!=mode || waitingPhase!=phase || elapsed-lastWait>=5000)
				{
					std::fprintf(stderr,"native scenery selection %s phase=%d elapsed_ms=%lld queued=%lld popup=%lld ani=%.6f busy=%s load_object=%lld load_script=%lld\n",
						label,phase,static_cast<long long>(elapsed),static_cast<long long>(queued),static_cast<long long>(app->popup_current),
						VarType(app->popup_ani).ToReal(),qPrintable(app->window_busy.ToStr().QStr()),
						static_cast<long long>(loadPopup?loadPopup->load_object:null_),static_cast<long long>(loadPopup?loadPopup->load_script:null_));
					std::fflush(stderr);
					waitingMode=mode;
					waitingPhase=phase;
					lastWait=elapsed;
				}
				return true;
			}
			ScopeAny scope(app->id);
			auto scene=[&]() -> obj_timeline* {
				obj_timeline* found=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY)
					{
						check(!found,"unexpected second scenery root");
						found=t;
					}
				return found;
			};
			auto resource=[&]() -> obj_resource* {
				auto* t=scene();
				check(t,"native scenery root absent");
				const auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());
				check(owner && owner->type==e_temp_type_SCENERY,"native scenery template missing");
				auto* res=ObjTypeOpt(obj_resource,owner->scenery.ToInt());
				check(res && res->type==e_res_type_SCHEMATIC,"native scenery resource missing");
				return res;
			};
			auto painting=[&]() -> obj_timeline* {
				auto* t=scene();
				if (!t) return nullptr;
				obj_timeline* found=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* part=ObjTypeOpt(obj_timeline,id);part && part->part_of==t->id &&
						part->type==e_tl_type_SPECIAL_BLOCK && part->model_name==StringType("painting"))
					{
						check(!found && state_vars_get_value(part->model_state,StringType("variant"))==StringType("painting_kebab"),
							"native painting extraction differs");
						found=part;
					}
				return found;
			};
			auto modelPart=[&]() -> obj_timeline* {
				auto* p=painting();
				check(p && p->part_list!=null_ && ds_list_size(p->part_list)==1,"native actual painting model part missing");
				auto* part=ObjTypeOpt(obj_timeline,DsList(p->part_list).Value(0).ToInt());
				check(part && part->type==e_tl_type_MODEL_PART && part->part_of==p->id,"native actual painting part invalid");
				return part;
			};
			auto ui=[&](obj_timeline* expected) {
				const auto* frame=ObjTypeOpt(obj_tab,app->frame_editor);
				const auto* timeline=ObjTypeOpt(obj_tab,app->timeline_editor);
				const auto* transform=frame?ObjTypeOpt(obj_category,frame->transform):nullptr;
				check(frame && timeline && transform,"native editor categories absent");
				int count=0;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (const auto* t=ObjTypeOpt(obj_timeline,id);t && t->selected>0) ++count;
				if (expected)
					check(count==1 && expected->selected>0 && expected->value_type.IntValue(e_value_type_TRANSFORM_POS)>0 &&
						global::tl_edit==expected->id && global::tl_edit_amount==1 && frame->show>0 && timeline->show>0 &&
						transform->enabled>0 && transform->show>0,"actual selected transform panel differs");
				else
					check(count==0 && global::tl_edit==null_ && global::tl_edit_amount==0 && global::tl_focus==null_ &&
						!(frame->show>0) && !(timeline->show>0) && !(transform->enabled>0) && !(transform->show>0),
						"actual removed selection left frame editor open");
			};
			auto verifySource=[&] {
				check(bytes(source)==sourceBytes && bytes(QDir(app->project_folder.QStr()).filePath(resource()->filename.ToStr().QStr()))==sourceBytes,
					"owned source or project schematic changed");
			};
			auto filter=[&] {
				auto* res=resource();
				global::res_edit=res->id;
				action_res_block_settings(scope,false,ArrType::From({}),res->scenery_integrity,res->scenery_palette,
					res->scenery_randomize,res->scenery_filter_enabled,res->scenery_filter_mode,array_copy_1d(res->scenery_filter_array));
				check(bool(res->ready)==!async,"native filter did not take expected sync/async path");
			};
			if (phase==0)
			{
				popup_close(scope);
				project_reset(scope);
				const QString folder=QDir(root).filePath(QString("project-")+label);
				check(QDir().mkpath(folder),"cannot create owned project folder");
				source=QDir(root).filePath(async?"async.schem":"sync.schem");
				sourceBytes=bytes(source);
				check((sourceBytes.size()>50*1024)==async,"source size class differs");
				file=QDir(folder).filePath("scenery-selection.miproject");
				app->project_folder=StringType(folder);
				app->project_file=StringType(file);
				app->project_name=StringType("scenery selection");
				check(asset_load(scope,StringType(source)) && bool(resource()->ready)==!async,"actual native import path differs");
				phase=1;
			}
			else if (phase==1)
			{
				if (!resource()->ready) return true;
				check(modelPart(),"native model part import missing");
				verifySource();
				check(project_save(scope) && project_load(scope,StringType(file),true),"native scenery project save/reopen failed");
				phase=2;
			}
			else if (phase==2)
			{
				if (!scene() || !resource()->ready) return true;
				auto* extracted=painting();
				check(extracted,"native reopened painting missing");
				rootId=sid(extracted);
				partId=sid(modelPart());
				check(resource()->scenery_tl_all_types>0,"native initial extraction disabled");
				verifySource();
				auto* target=unrelated?ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA)):modelPart();
				check(target,"native ordinary selection target missing");
				selectedId=sid(target);
				tl_deselect_all();
				tl_select(ScopeAny(target->id));
				app_update_tl_edit(scope);
				ui(target);
				phase=3;
			}
			else if (phase==3)
			{
				auto* target=live(selectedId);
				check(target && (unrelated || target==modelPart()),"native initial selected identity differs");
				ui(target);
				std::fprintf(stderr,"native scenery selection %s actual initial draw selected transform panel id=%s\n",label,qPrintable(selectedId));
				historyBefore=app->history_amount-app->history_pos;
				filter();
				phase=4;
			}
			else if (phase==4)
			{
				if (!resource()->ready) return true;
				check(!painting() && !live(partId) && !live(rootId) && app->history_amount==historyBefore+1 &&
					app->history_pos==0,"native ordinary filter off did not remove extracted timeline");
				ui(nullptr);
				verifySource();
				action_toolbar_undo(scope);
				check(bool(resource()->ready)==!async,"native ordinary filter undo path differs");
				phase=5;
			}
			else if (phase==5)
			{
				if (!resource()->ready) return true;
				check(app->history_pos==1 && painting() && sid(painting())==rootId && sid(modelPart())==partId,
					"native ordinary filter undo did not restore exact extracted identities");
				auto* target=live(selectedId);
				check(target && (unrelated || target==modelPart()),"native undo selected identity differs");
				ui(target);
				verifySource();
				std::fprintf(stderr,"native scenery selection %s undo restored selected identity and actual open transform panel before redo\n",label);
				std::fflush(stderr);
				action_toolbar_redo(scope);
				check(bool(resource()->ready)==!async,"native ordinary filter redo path differs");
				phase=6;
			}
			else if (phase==6)
			{
				if (!resource()->ready) return true;
				check(!painting() && !live(partId) && !live(rootId) && app->history_pos==0 &&
					app->history_amount==historyBefore+1,"native ordinary redo extraction/history differs");
				if (unrelated)
				{
					auto* target=live(selectedId);
					check(target && target->type==e_tl_type_CAMERA,"unrelated authored camera lost");
					ui(target);
				}
				else
				{
					check(!live(selectedId),"removed selected extracted timeline survived");
					ui(nullptr);
				}
				verifySource();
				std::fprintf(stderr,"native scenery selection %s actual post-redo draw and exact source/history passed\n",label);
				if (++mode<3)
					phase=0;
				else
				{
					std::fprintf(stderr,"native ordinary scenery selection sync and async redo lifecycle passed\n");
					project_reset(scope);
					phase=-1;
					qApp->exit(0);
				}
			}
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native scenery selection mode=%d phase=%d failed: %s\n",mode,phase,qPrintable(error));
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native scenery selection mode=%d phase=%d failed: %s\n",mode,phase,error.what());
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeOrdinaryReopenIdsTest()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_ORDINARY_REOPEN_ROOT");
		static QElapsedTimer deadline;
		static int phase=0,mode=0,historyBefore=0;
		static IntType importHistory=null_, laterHistory=null_, laterSeed=0,baseTimelines=0,baseTemplates=0,baseResources=0;
		static IntType rigHistory=0,rigTimelines=0,rigTemplates=0;
		static QString file,source,authoredItem,authoredTemplate,authoredName,rigPath;
		static QByteArray sourceBytes,rigBytes;
		static QMap<QString,QString> serialized,reopened,copied;
		static bool allExact=true;
		if (root.isEmpty()) return false;
		if (phase<0) return true;
		if (!deadline.isValid()) deadline.start();
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		auto bytes=[](const QString& path) {
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) throw QString("cannot read owned ordinary fixture: ")+path;
			return f.readAll();
		};
		auto sid=[](const auto* obj) { return obj->save_id.ToStr().QStr(); };
		auto live=[](const QString& id) { return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt()); };
		try
		{
			check(deadline.elapsed()<180000,"native ordinary reopen timeout");
			if (!global::_app || !Region::loader || global::mc_res==null_ || !World::preview) return true;
			auto* app=global::_app;
			const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready) return true;
			const auto* popup=ObjTypeOpt(obj_popup,app->popup_current);
			if (load_active() || ds_priority_size(global::load_queue)>0 || app->popup_current==app->popup_loading ||
				(popup && popup->block>0) || app->window_state!="" || app->window_busy!="")
				return true;
			ScopeAny scope(app->id);
			const bool async=mode!=0;
			const char* label=async?"async":"sync";
			auto scenes=[] {
				QVector<obj_timeline*> rows;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY)
						rows.append(t);
				return rows;
			};
			auto scene=[&]() -> obj_timeline* {
				const auto rows=scenes();
				check(rows.size()<=1,"unexpected additional ordinary scenery root");
				return rows.empty()?nullptr:rows.front();
			};
			auto resFor=[&](obj_timeline* t) -> obj_resource* {
				check(t && t->type==e_tl_type_SCENERY,"ordinary scenery root absent");
				const auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());
				check(owner && owner->type==e_temp_type_SCENERY,"ordinary native scenery template absent");
				auto* res=ObjTypeOpt(obj_resource,owner->scenery.ToInt());
				check(res && res->type==e_res_type_SCHEMATIC,"ordinary native scenery resource absent");
				return res;
			};
			auto paintFor=[&](obj_timeline* t) -> obj_timeline* {
				obj_timeline* paint=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* p=ObjTypeOpt(obj_timeline,id);p && p->part_of==t->id &&
						p->type==e_tl_type_SPECIAL_BLOCK && p->model_name==StringType("painting"))
					{
						check(!paint && p->parent==t->id && state_vars_get_value(p->model_state,StringType("variant"))==StringType("painting_kebab"),"ordinary painting model differs");
						paint=p;
					}
				check(paint && ds_list_size(paint->part_list)==1,"ordinary painting geometry absent");
				return paint;
			};
			auto partFor=[&](obj_timeline* p) {
				auto* part=ObjTypeOpt(obj_timeline,DsList(p->part_list).Value(0).ToInt());
				check(part && part->type==e_tl_type_MODEL_PART && part->part_of==p->id && part->parent==p->id,"ordinary painting part relationship lost");
				return part;
			};
			auto capture=[&](obj_timeline* t) {
				auto* p=paintFor(t);
				const auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());
				check(owner && resFor(t)->ready,"ordinary scenery resource not ready");
				return QMap<QString,QString>{{"scene",sid(t)},{"template",sid(owner)},{"resource",sid(resFor(t))},
					{"painting",sid(p)},{"part",sid(partFor(p))}};
			};
			auto verifyAuthored=[&](const QString& name) {
				auto* item=live(authoredItem);
				const auto* t=ObjTypeOpt(obj_template,save_id_find(StringType(authoredTemplate)).ToInt());
				check(item && t && item->temp==t->id && item->parent==app->id && item->name==StringType(name) &&
					item->part_of==null_ && t->type==e_temp_type_ITEM && t->count==1 && t->item_vbuffer!=null_,
					"independent ordinary authored item changed");
			};
			auto update=[&] {
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				app_update_animate(scope,false,null_,true);
			};
			auto verifySaved=[&](const QString& path,const QMap<QString,QString>& ids) {
				const auto doc=QJsonDocument::fromJson(bytes(path)).object();
				for (const QString& role:{QString("scene"),QString("painting"),QString("part"),QString("template"),QString("resource")})
				{
					const QString key=role=="template"?"templates":role=="resource"?"resources":"timelines";
					int count=0;
					for (const auto& entry:doc[key].toArray())
						if (entry.toObject()["id"].toString()==ids[role]) ++count;
					check(count==1,QString("ordinary saved ID missing or duplicate: ")+role);
				}
			};
			if (phase==0)
			{
				popup_close(scope);
				project_reset(scope);
				const QString folder=QDir(root).filePath(QString("project-")+label);
				check(QDir().mkpath(folder),"cannot create owned ordinary project");
				file=QDir(folder).filePath("ordinary-reopen.miproject");
				source=QDir(root).filePath(QString(label)+".schem");
				sourceBytes=bytes(source);
				check((sourceBytes.size()>50*1024)==async,"ordinary source size class differs");
				app->project_folder=StringType(folder); app->project_file=StringType(file);
				app->project_name=StringType("ordinary reopen");
				const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
				check(assets,"ordinary native item assets absent");
				const auto slot=minecraft_assets_texture_picker_slot_find(StringType("item/apple"),assets->item_texture_list);
				check(slot>=0,"ordinary apple fixture slot absent");
				auto* t=new obj_template;
				t->creator=app->id; t->type=e_temp_type_ITEM; t->name=StringType("authored apple");
				t->item_tex=project_pack_res; t->item_tex_material=project_pack_res; t->item_tex_normal=project_pack_res;
				t->item_slot=slot; t->item_3d=true; t->item_bounce=false; t->item_spin=false; t->item_face_camera=false;
				temp_update(ScopeAny(t->id));
				auto* item=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(t->id)));
				check(item && item->temp==t->id && t->item_vbuffer!=null_,"ordinary authored item creation failed");
				temp_add_lists(ScopeAny(t->id));
				authoredTemplate=sid(t); authoredItem=sid(item); authoredName=item->name.ToStr().QStr();
				update();
				project_reset_loaded(scope);
				verifyAuthored(authoredName);
				baseTimelines=Object::GetAll(ID_obj_timeline).size();
				baseTemplates=Object::GetAll(ID_obj_template).size();
				baseResources=Object::GetAll(ID_obj_resource).size();
				historyBefore=app->history_amount;
				check(asset_load(scope,StringType(source)) && app->history_amount==historyBefore+1 &&
					bool(resFor(scene())->ready)==!async,"ordinary real native import differs");
				importHistory=app->history.Value(0).ToInt();
				phase=1;
			}
			else if (phase==1)
			{
				auto* t=scene();
				if (!t || !resFor(t)->ready) return true;
				const auto prior=capture(t);
				verifyAuthored(authoredName);
				tl_deselect_all();
				tl_select(ScopeAny(live(authoredItem)->id));
				const auto seedBeforeRename=global::save_id_seed;
				action_tl_name(scope,StringType("later ordinary rename"));
				check(app->history_amount==historyBefore+2 && app->history_pos==0,"ordinary later action not added");
				laterHistory=app->history.Value(0).ToInt();
				const auto* history=ObjTypeOpt(obj_history,laterHistory);
				check(history && history->script==ID_action_tl_name,"ordinary later history action differs");
				laterSeed=history->save_save_id_seed;
				check(laterSeed==seedBeforeRename,"ordinary later action seed differs");
				action_toolbar_undo(scope);
				verifyAuthored(authoredName);
				check(app->history_pos==1 && capture(scene())==prior,"ordinary later undo changed original import");
				action_toolbar_undo(scope);
				check(app->history_pos==2 && !scene() &&
					Object::GetAll(ID_obj_timeline).size()==baseTimelines && Object::GetAll(ID_obj_template).size()==baseTemplates &&
					Object::GetAll(ID_obj_resource).size()==baseResources,"ordinary import undo leaked or removed objects");
				verifyAuthored(authoredName);
				action_toolbar_redo(scope);
				phase=2;
			}
			else if (phase==2)
			{
				auto* t=scene();
				if (!t || !resFor(t)->ready) return true;
				check(app->history_pos==1 && app->history.Value(1)==importHistory,"ordinary older import redo history differs");
				serialized=capture(t);
				verifyAuthored(authoredName);
				const auto seedAfterImport=global::save_id_seed;
				action_toolbar_redo(scope);
				verifyAuthored("later ordinary rename");
				check(app->history_pos==0 && app->history.Value(0)==laterHistory && capture(scene())==serialized,
					"ordinary later redo changed older import before save");
				std::fprintf(stderr,"native ordinary reopen %s later history replay seed after import=%lld later_recorded=%lld replayed=%lld\n",
					label,static_cast<long long>(seedAfterImport),static_cast<long long>(laterSeed),static_cast<long long>(global::save_id_seed));
				check(project_save(scope),"ordinary native project save failed");
				verifySaved(file,serialized);
				std::fprintf(stderr,"native ordinary reopen %s exact saved IDs scene=%s template=%s resource=%s painting=%s part=%s\n",label,
					qPrintable(serialized["scene"]),qPrintable(serialized["template"]),qPrintable(serialized["resource"]),
					qPrintable(serialized["painting"]),qPrintable(serialized["part"]));
				check(project_load(scope,StringType(file),true),"ordinary native project reopen failed");
				phase=3;
			}
			else if (phase==3)
			{
				auto* t=scene();
				if (!t || !resFor(t)->ready) return true;
				update();
				reopened=capture(t);
				verifyAuthored("later ordinary rename");
				verifySaved(file,serialized);
				for (auto it=serialized.cbegin();it!=serialized.cend();++it)
					std::fprintf(stderr,"native ordinary reopen %s role=%s disk=%s live=%s exact=%d\n",label,qPrintable(it.key()),
						qPrintable(it.value()),qPrintable(reopened.value(it.key())),int(it.value()==reopened.value(it.key())));
				allExact=allExact && reopened==serialized;
				rigPath=QDir(QFileInfo(file).absolutePath()).filePath("ordinary-collision.miobject");
				check(!QFileInfo::exists(rigPath),"owned ordinary object export unexpectedly exists");
				global::save_folder=filename_dir(StringType(rigPath));
				global::load_folder=app->project_folder;
				project_save_start(StringType(rigPath),false);
				tl_save(ScopeAny(t->id));
				project_save_objects(scope);
				project_save_done();
				rigBytes=bytes(rigPath);
				verifySaved(rigPath,reopened);
				rigHistory=app->history_amount-app->history_pos;
				rigTimelines=Object::GetAll(ID_obj_timeline).size();
				rigTemplates=Object::GetAll(ID_obj_template).size();
				check(asset_load(scope,StringType(rigPath)) && app->history_amount==rigHistory+1,"real ordinary selected-object collision import failed");
				phase=4;
			}
			else if (phase==4 || phase==5)
			{
				const auto rows=scenes();
				check(rows.size()==2,"real ordinary selected-object import did not create two scenery roots");
				for (auto* row:rows)
					if (!resFor(row)->ready) return true;
				update();
				auto* original=live(reopened["scene"]);
				check(original && capture(original)==reopened,"real ordinary collision remapped original object IDs");
				auto* copiedScene=rows[0]==original?rows[1]:rows[0];
				const auto current=capture(copiedScene);
				for (const QString& role:{QString("scene"),QString("template"),QString("painting"),QString("part")})
					check(current[role]!=reopened[role],QString("real ordinary incoming ID collision not remapped: ")+role);
				if (phase==4)
					copied=current;
				else
					check(copied==current,"real ordinary selected-object replay remap differs");
				verifyAuthored("later ordinary rename");
				action_toolbar_undo(scope);
				check(scenes().size()==1 && capture(scene())==reopened &&
					Object::GetAll(ID_obj_timeline).size()==rigTimelines && Object::GetAll(ID_obj_template).size()==rigTemplates &&
					bytes(rigPath)==rigBytes && bytes(source)==sourceBytes,"ordinary selected-object undo changed original or leaked objects");
				if (phase==4)
				{
					action_toolbar_redo(scope);
					phase=5;
				}
				else
				{
					std::fprintf(stderr,"native ordinary reopen %s genuine selected-object collision remap and undo redo exact\n",label);
					if (++mode<2) phase=0;
					else
					{
						check(allExact,"ordinary full project reopen remapped persisted IDs after real older history replay");
						std::fprintf(stderr,"native ordinary full reopen IDs and genuine object collision controls passed\n");
						project_reset(scope);
						phase=-1;
						qApp->exit(0);
					}
				}
			}
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native ordinary reopen mode=%d phase=%d failed: %s\n",mode,phase,qPrintable(error));
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native ordinary reopen mode=%d phase=%d failed: %s\n",mode,phase,error.what());
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		return true;
	}

	static bool RunNativeOrdinaryIdReferenceTest()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_ORDINARY_REFERENCE_ROOT");
		static QElapsedTimer deadline;
		static int phase=0;
		static QString file,rigPath,packId,aId,bId,markerId;
		static QByteArray packBytes,aBytes,bBytes,rigBytes;
		static QMap<QString,QString> original,copied;
		static IntType historyBefore=0,resourceCount=0,templateCount=0,timelineCount=0,particleCount=0,markerCount=0;
		if (root.isEmpty()) return false;
		if (phase<0) return true;
		if (!deadline.isValid()) deadline.start();
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		auto bytes=[](const QString& path) {
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) throw QString("cannot read owned reference fixture: ")+path;
			return f.readAll();
		};
		auto sid=[](const auto* obj) { return obj->save_id.ToStr().QStr(); };
		auto live=[](const QString& id) { return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt()); };
		auto resource=[](const QString& id) { return ObjTypeOpt(obj_resource,save_id_find(StringType(id)).ToInt()); };
		try
		{
			check(deadline.elapsed()<180000,"native reference fixture timeout");
			if (!global::_app || !Region::loader || global::mc_res==null_ || !World::preview) return true;
			auto* app=global::_app;
			const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready) return true;
			const auto* popup=ObjTypeOpt(obj_popup,app->popup_current);
			if (load_active() || ds_priority_size(global::load_queue)>0 || app->popup_current==app->popup_loading ||
				(popup && popup->block>0) || app->window_state!="" || app->window_busy!="")
				return true;
			ScopeAny scope(app->id);
			auto update=[&] {
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				app_update_animate(scope,false,null_,true);
			};
			auto ready=[&](const QString& id,IntType type) {
				const auto* r=resource(id);
				return r && r->type==type && r->ready;
			};
			auto checkSource=[&] {
				check(bytes(QDir(root).filePath("reference-pack.zip"))==packBytes &&
					bytes(QDir(root).filePath("reference-a.png"))==aBytes &&
					bytes(QDir(root).filePath("reference-b.png"))==bBytes,"native reference source bytes changed");
			};
			auto checkTexture=[&](const obj_resource* r,const QByteArray& expected) {
				check(r && r->type==e_res_type_TEXTURE && r->ready && r->texture!=null_,"native texture reference missing");
				const QString filename=r->filename.ToStr().QStr();
				check(QFileInfo(filename).fileName()==filename &&
					bytes(QDir(app->project_folder.QStr()).filePath(filename))==expected,"native selected texture bytes differ");
			};
			auto checkProjectRefs=[&] {
				const auto* pack=resource(packId);
				const auto* ra=resource(aId);
				const auto* rb=resource(bId);
				check(pack && pack->ready && pack->type==e_res_type_PACK && app->project_pack==pack->id &&
					ra && rb && app->env_background_image==ra->id && app->env_sky_sun_tex==rb->id,
					"native project pack or environment texture reference misrouted");
				checkTexture(ra,aBytes); checkTexture(rb,bBytes);
				const auto* marker=ObjTypeOpt(obj_marker,save_id_find(StringType(markerId)).ToInt());
				check(marker && marker->name==StringType("reference marker") && marker->pos==9 &&
					ds_list_find_index(app->timeline_marker_list,marker->id)>=0,"native marker identity or list reference changed");
				checkSource();
			};
			auto capture=[&](obj_timeline* folder) {
				check(folder && folder->type==e_tl_type_FOLDER && folder->name==StringType("reference folder"),"native reference root missing");
				obj_timeline *owner=nullptr,*target=nullptr,*item=nullptr,*emitter=nullptr,*modifier=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->parent==folder->id)
					{
						if (t->type==e_tl_type_CAMERA && t->name==StringType("reference owner")) owner=t;
						if (t->type==e_tl_type_CAMERA && t->name==StringType("reference target")) target=t;
						if (t->type==e_tl_type_ITEM) item=t;
						if (t->type==e_tl_type_PARTICLE_SPAWNER) emitter=t;
					}
				check(owner && target && item && emitter,"native reference folder children missing");
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->parent==owner->id && t->type==e_tl_type_MODIFIER)
					{
						check(!modifier,"unexpected duplicate copy position modifier");
						modifier=t;
					}
				check(modifier && modifier->modifier_parent==owner->id && modifier->modifier_type==e_modifier_COPY_POS &&
					ds_list_size(modifier->keyframe_list)==2,"native modifier/keyframe relationship changed");
				for (IntType i=0;i<2;++i)
				{
					const auto* key=ObjTypeOpt(obj_keyframe,DsList(modifier->keyframe_list).Value(i).ToInt());
					check(key && key->position==i*8 && key->timeline==modifier->id &&
						key->value.Value(e_value_POS_TARGET)==target->id,"native keyed target misrouted");
				}
				const auto* it=ObjTypeOpt(obj_template,item->temp.ToInt());
				const auto* pt=ObjTypeOpt(obj_template,emitter->temp.ToInt());
				check(it && it->type==e_temp_type_ITEM && it->item_vbuffer!=null_ && pt && pt->type==e_temp_type_PARTICLE_SPAWNER &&
					ds_list_size(pt->pc_type_list)==1,"native item/particle templates changed");
				const auto* ra=ObjTypeOpt(obj_resource,it->item_tex.ToInt());
				const auto* rb=ObjTypeOpt(obj_resource,it->item_tex_material.ToInt());
				check(ra && rb && ra!=rb && it->item_tex_normal==ra->id,"native template textures misrouted");
				checkTexture(ra,aBytes); checkTexture(rb,bBytes);
				const auto* particle=ObjTypeOpt(obj_particle_type,DsList(pt->pc_type_list).Value(0).ToInt());
				check(particle && particle->creator==pt->id && particle->temp==it->id &&
					particle->sprite_tex==ra->id && particle->sprite_template_tex==rb->id,"native particle references misrouted");
				return QMap<QString,QString>{{"folder",sid(folder)},{"owner",sid(owner)},{"target",sid(target)},{"modifier",sid(modifier)},
					{"item",sid(item)},{"itemTemplate",sid(it)},{"emitter",sid(emitter)},{"particleTemplate",sid(pt)},
					{"particleType",sid(particle)},{"textureA",sid(ra)},{"textureB",sid(rb)}};
			};
			auto rootFolders=[] {
				QVector<obj_timeline*> found;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_FOLDER && t->name==StringType("reference folder"))
						found.append(t);
				return found;
			};
			auto checkDisk=[&](const QString& path,const QMap<QString,QString>& ids,bool project) {
				const auto doc=QJsonDocument::fromJson(bytes(path)).object();
				auto row=[&](const QString& list,const QString& id) {
					QJsonObject found;
					for (const auto& entry:doc[list].toArray())
						if (entry.toObject()["id"].toString()==id)
						{
							check(found.isEmpty(),"duplicate native serialized reference ID");
							found=entry.toObject();
						}
					check(!found.isEmpty(),"missing native serialized reference ID: "+id);
					return found;
				};
				const auto item=row("templates",ids["itemTemplate"])["item"].toObject();
				check(item["tex"].toString()==ids["textureA"] && item["tex_material"].toString()==ids["textureB"] &&
					item["tex_normal"].toString()==ids["textureA"],"native serialized item texture references differ");
				const auto particleRows=row("templates",ids["particleTemplate"])["particles"].toObject()["types"].toArray();
				check(particleRows.size()==1,"native serialized particle type missing");
				const auto p=particleRows[0].toObject();
				check(p["id"].toString()==ids["particleType"] && p["temp"].toString()==ids["itemTemplate"] &&
					p["sprite_tex"].toString()==ids["textureA"] && p["sprite_template_tex"].toString()==ids["textureB"],
					"native serialized particle references differ");
				const auto m=row("timelines",ids["modifier"]);
				const QString targetName=DsList(global::value_name_list).Value(e_value_POS_TARGET).ToStr().QStr();
				check(m["parent"].toString()==ids["owner"] && m["keyframes"].toObject()["0"].toObject()[targetName].toString()==ids["target"] &&
					m["keyframes"].toObject()["8"].toObject()[targetName].toString()==ids["target"],"native serialized modifier target differs");
				row("resources",ids["textureA"]); row("resources",ids["textureB"]);
				if (project)
				{
					check(doc["project"].toObject()["pack"].toString()==packId &&
						doc["environment"].toObject()["image"].toString()==aId &&
						doc["environment"].toObject()["sky_sun_tex"].toString()==bId,"native serialized project pack/environment refs differ");
					row("resources",packId); row("markers",markerId);
				}
			};
			if (phase==0)
			{
				popup_close(scope);
				project_reset(scope);
				const QString folder=QDir(root).filePath("project");
				check(QDir().mkpath(folder),"cannot create owned native reference project");
				file=QDir(folder).filePath("references.miproject");
				app->project_folder=StringType(folder); app->project_file=StringType(file); app->project_name=StringType("references");
				const QString pa=QDir(root).filePath("reference-a.png"),pb=QDir(root).filePath("reference-b.png"),pack=QDir(root).filePath("reference-pack.zip");
				aBytes=bytes(pa); bBytes=bytes(pb); packBytes=bytes(pack);
				auto create=[&](const QString& path,IntType type) {
					const IntType id=new_res(scope,StringType(path),type);
					auto* r=ObjTypeOpt(obj_resource,id);
					check(r && !r->replaced,"native reference resource creation failed");
					r->loaded=true;
					res_load(ScopeAny(id));
					return sid(r);
				};
				aId=create(pa,e_res_type_TEXTURE); bId=create(pb,e_res_type_TEXTURE); packId=create(pack,e_res_type_PACK);
				phase=1;
			}
			else if (phase==1)
			{
				if (!ready(aId,e_res_type_TEXTURE) || !ready(bId,e_res_type_TEXTURE) || !ready(packId,e_res_type_PACK)) return true;
				action_project_pack(scope,resource(packId)->id,false);
				phase=2;
			}
			else if (phase==2)
			{
				const auto* ra=resource(aId); const auto* rb=resource(bId);
				check(ra && rb && resource(packId) && app->project_pack==resource(packId)->id,"native reference initial pack binding missing");
				app->env_background_image=ra->id; app->env_background_image_show=true; app->env_sky_sun_tex=rb->id;
				auto* folder=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_FOLDER));
				auto* owner=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
				auto* target=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_CAMERA));
				check(folder && owner && target,"native reference timeline creation failed");
				folder->name=StringType("reference folder"); owner->name=StringType("reference owner"); target->name=StringType("reference target");
				tl_set_parent(ScopeAny(owner->id),folder->id); tl_set_parent(ScopeAny(target->id),folder->id);
				auto* modifier=ObjTypeOpt(obj_timeline,new_tl(e_tl_type_MODIFIER));
				check(modifier,"native reference modifier creation failed");
				modifier->modifier_type=e_modifier_COPY_POS; modifier->modifier_parent=owner->id;
				tl_update(ScopeAny(modifier->id)); tl_set_parent(ScopeAny(modifier->id),owner->id);
				modifier->value[e_value_POS_TARGET]=target->id;
				for (IntType frame:{IntType(0),IntType(8)})
				{
					auto* key=ObjTypeOpt(obj_keyframe,tl_keyframe_add(ScopeAny(modifier->id),frame));
					check(key,"native reference key creation failed");
					key->value[e_value_POS_TARGET]=target->id;
				}
				modifier->value_default[e_value_POS_TARGET]=null_; modifier->keyframe_value_cache_valid=false;
				auto* it=new obj_template;
				it->creator=app->id; it->type=e_temp_type_ITEM; it->name=StringType("reference item");
				it->item_tex=ra->id; it->item_tex_material=rb->id; it->item_tex_normal=ra->id; it->item_slot=0; it->item_3d=true;
				temp_update(ScopeAny(it->id));
				auto* item=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(it->id)));
				check(item && it->item_vbuffer!=null_,"native reference item geometry missing");
				temp_add_lists(ScopeAny(it->id)); tl_set_parent(ScopeAny(item->id),folder->id);
				auto* pt=new obj_template;
				pt->creator=app->id; pt->type=e_temp_type_PARTICLE_SPAWNER; pt->name=StringType("reference particles");
				temp_particles_init(ScopeAny(pt->id)); pt->pc_spawn_amount=0;
				auto* particle=ObjTypeOpt(obj_particle_type,temp_particles_type_add(ScopeAny(pt->id)));
				check(particle,"native reference particle type creation failed");
				particle->temp=it->id; particle->sprite_tex=ra->id; particle->sprite_template_tex=rb->id;
				ptype_update_sprite_vbuffers(ScopeAny(particle->id));
				temp_update(ScopeAny(pt->id));
				auto* emitter=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(pt->id)));
				check(emitter,"native reference particle emitter creation failed");
				temp_add_lists(ScopeAny(pt->id)); tl_set_parent(ScopeAny(emitter->id),folder->id);
				auto* marker=new obj_marker;
				marker->name=StringType("reference marker"); marker->pos=9;
				ds_list_add({app->timeline_marker_list,marker->id}); marker_list_sort(scope); markerId=sid(marker);
				project_reset_loaded(scope); update();
				original=capture(folder);
				checkProjectRefs();
				check(project_save(scope),"native reference initial save failed");
				checkDisk(file,original,true);
				std::fprintf(stderr,"native five-type reference graph and project pack/environment serialized exact\n");
				check(project_load(scope,StringType(file),true),"native reference full reopen failed");
				phase=3;
			}
			else if (phase==3)
			{
				check(ready(aId,e_res_type_TEXTURE) && ready(bId,e_res_type_TEXTURE) && ready(packId,e_res_type_PACK),
					"native reopened resource identities or readiness differ");
				update();
				check(rootFolders().size()==1 && capture(live(original["folder"]))==original,"native canonical reference graph IDs or links changed on full reopen");
				checkProjectRefs(); checkDisk(file,original,true);
				std::fprintf(stderr,"native five-type reference graph and project pack/environment full reopen exact\n");
				rigPath=QDir(QFileInfo(file).absolutePath()).filePath("reference-collision.miobject");
				check(!QFileInfo::exists(rigPath),"owned native reference object output exists");
				global::save_folder=filename_dir(StringType(rigPath)); global::load_folder=app->project_folder;
				project_save_start(StringType(rigPath),false); tl_save(ScopeAny(live(original["folder"])->id)); project_save_objects(scope); project_save_done();
				rigBytes=bytes(rigPath); checkDisk(rigPath,original,false);
				historyBefore=app->history_amount-app->history_pos;
				resourceCount=Object::GetAll(ID_obj_resource).size(); templateCount=Object::GetAll(ID_obj_template).size();
				timelineCount=Object::GetAll(ID_obj_timeline).size(); particleCount=Object::GetAll(ID_obj_particle_type).size();
				markerCount=Object::GetAll(ID_obj_marker).size();
				check(asset_load(scope,StringType(rigPath)) && app->history_amount==historyBefore+1,"native reference object collision import failed");
				phase=4;
			}
			else if (phase==4 || phase==5)
			{
				const auto roots=rootFolders();
				check(roots.size()==2 && live(original["folder"]),"native reference collision root missing");
				update();
				check(capture(live(original["folder"]))==original,"native selected-object import changed original references");
				checkProjectRefs();
				auto* other=roots[0]==live(original["folder"])?roots[1]:roots[0];
				const auto current=capture(other);
				for (auto it=original.cbegin();it!=original.cend();++it)
					check(current.value(it.key())!=it.value(),"native incoming collision not remapped: "+it.key());
				if (phase==4) copied=current;
				else check(copied==current,"native incoming reference redo remap changed IDs");
				action_toolbar_undo(scope);
				check(rootFolders().size()==1 && capture(live(original["folder"]))==original &&
					Object::GetAll(ID_obj_resource).size()==resourceCount && Object::GetAll(ID_obj_template).size()==templateCount &&
					Object::GetAll(ID_obj_timeline).size()==timelineCount && Object::GetAll(ID_obj_particle_type).size()==particleCount &&
					Object::GetAll(ID_obj_marker).size()==markerCount && bytes(rigPath)==rigBytes,
					"native reference collision undo leaked or changed original objects");
				checkProjectRefs();
				if (phase==4)
				{
					action_toolbar_redo(scope); phase=5;
				}
				else
				{
					std::fprintf(stderr,"native canonical resource template timeline particle collision remaps, marker and project references exact through undo redo\n");
					project_reset(scope); phase=-1; qApp->exit(0);
				}
			}
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native ordinary references phase=%d failed: %s\n",phase,qPrintable(error)); std::fflush(stderr); phase=-1; qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native ordinary references phase=%d failed: %s\n",phase,error.what()); std::fflush(stderr); phase=-1; qApp->exit(1);
		}
		return true;
	}

static bool RunNativePlainFrameTest()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_PLAIN_FRAME_ROOT");
		static const bool structure=qEnvironmentVariable("MINEIMATOR_NATIVE_PLAIN_FRAME_FORMAT")=="structure";
		static const bool extraRequested=qEnvironmentVariable("MINEIMATOR_NATIVE_PLAIN_FRAME_EXTRA")=="emerald";
		static bool hasExtra=false;
		static QElapsedTimer deadline;
		static int phase=0,layout=0;
		static bool allExact=true;
		static QString file,source;
		static QByteArray sourceBytes;
		static IntType templates=0,timelines=0,resources=0,historyBefore=0;
		static QMap<QString,QString> savedIds;
		static QString authoredId,authoredTemplateId;
		static QString rigPath,originalSceneId,copiedSceneId,copiedAuthoredId,copiedAuthoredTemplateId;
		static QByteArray rigBytes;
		static IntType rigBeforeHistory=0,rigBeforeTimelines=0,rigBeforeTemplates=0;
		static QMap<QString,QString> remappedIds;
		if(root.isEmpty())return false;if(phase<0)return true;
		if(!deadline.isValid())deadline.start();
		auto check=[](bool ok,const QString& error){if(!ok)throw error;};
		auto bytes=[](const QString& path){QFile f(path);if(!f.open(QIODevice::ReadOnly))throw QString("cannot read plain frame fixture: ")+path;return f.readAll();};
		auto sid=[](const auto* obj){return obj->save_id.ToStr().QStr();};
		try
		{
			check(deadline.elapsed()<180000,"native plain frame timeout");
			if(!global::_app||!Region::loader||global::mc_res==null_||!World::preview)return true;
			const auto* mc=ObjTypeOpt(obj_resource,global::mc_res.ToInt());if(!mc||!mc->ready)return true;
			auto* app=global::_app;const auto* popup=ObjTypeOpt(obj_popup,app->popup_current);
			if(load_active()||ds_priority_size(global::load_queue)>0||app->popup_current==app->popup_loading||(popup&&popup->block>0)||app->window_state!=""||app->window_busy!="")return true;
			ScopeAny scope(app->id);const char* label=layout?"async":"sync";
			const auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);check(assets,"native plain item assets missing");
			auto slotName=[&](IntType slot){const auto decoded=minecraft_assets_texture_picker_slot_decode(slot,assets->item_texture_list);
				return decoded.Value(0)>=0?DsList(assets->item_texture_list.Value(decoded.Value(0))).Value(decoded.Value(1)).ToStr().QStr():QString();};
			const IntType appleSlot=minecraft_assets_texture_picker_slot_find(StringType("item/apple"),assets->item_texture_list),diamondSlot=minecraft_assets_texture_picker_slot_find(StringType("item/diamond"),assets->item_texture_list);
			check(appleSlot>=0&&diamondSlot>=0&&appleSlot!=diamondSlot&&slotName(appleSlot)=="item/apple"&&slotName(diamondSlot)=="item/diamond","native plain frame texture assets missing");
			const IntType emeraldSlot=minecraft_assets_texture_picker_slot_find(StringType("item/emerald"),assets->item_texture_list);
			if(extraRequested)check(emeraldSlot>=0&&emeraldSlot!=appleSlot&&emeraldSlot!=diamondSlot&&slotName(emeraldSlot)=="item/emerald","native emerald texture asset missing");
			auto names=[&]{QStringList result={"item/apple","item/diamond"};if(hasExtra)result.append("item/emerald");return result;};
			auto rotation=[](const QString& name){return name=="item/apple"?-135:(name=="item/diamond"?-225:-315);};
			auto scene=[&]() -> obj_timeline*{obj_timeline* found=nullptr;for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* t=ObjTypeOpt(obj_timeline,id);t&&t->type==e_tl_type_SCENERY){check(!found,"native plain frame ambiguous scenery");found=t;}return found;};
			auto liveResource=[&]{auto* t=scene();check(t,"native plain frame scenery missing");auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());check(owner&&owner->type==e_temp_type_SCENERY,"native plain frame owner missing");auto* res=ObjTypeOpt(obj_resource,owner->scenery.ToInt());check(res&&res->type==e_res_type_SCHEMATIC,"native plain frame resource missing");return res;};
			auto update=[&]{tl_update_list(scope);tl_update_matrix(scope);project_update_counts();app_update_animate(scope,false,null_,true);};
			auto observe=[&](const char* stage){
				update();auto* t=scene();check(t&&liveResource()->ready&&liveResource()->scenery_import_hobj==null_,"native plain frame import incomplete");
				QVector<obj_timeline*> frames;QMap<IntType,obj_timeline*> items;
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->part_of==t->id&&row->type==e_tl_type_SPECIAL_BLOCK&&row->model_name==StringType("item_frame"))
					{
						check(state_vars_get_value(row->model_state,StringType("variant"))==StringType("item_frame")&&ds_list_valid(row->part_list)&&ds_list_size(row->part_list)==1,"native plain frame part invalid");frames.append(row);
					}
				for(IntType id:Object::GetAll(ID_obj_timeline))
					if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_ITEM&&!row->generated_attachment_owner.isEmpty())
					{
						auto* owner=SceneryAttachment::Owner(row);check(owner&&frames.contains(owner)&&!items.contains(owner->id),"native plain frame duplicate/invalid ownership");items.insert(owner->id,row);
					}
				obj_timeline *appleFrame=nullptr,*diamondFrame=nullptr,*emeraldFrame=nullptr,*emptyFrame=nullptr;int emptyCount=0;QMap<QString,QString> ids;
				for(auto* frame:frames)
				{
					auto* child=items.value(frame->id);if(!child){emptyFrame=frame;++emptyCount;continue;}
					auto* temp=ObjTypeOpt(obj_template,child->temp.ToInt());
					check(temp&&temp->type==e_temp_type_ITEM&&temp->item_vbuffer!=null_&&temp->item_3d>0&&child->part_of==null_&&child->parent==DsList(frame->part_list).Value(0)&&child->generated_attachment_owner==sid(frame),"native plain frame item template/parent invalid");
					const auto texture=slotName(temp->item_slot.ToInt());const bool apple=texture=="item/apple",diamond=texture=="item/diamond",emerald=texture=="item/emerald";check(apple||diamond||(extraRequested&&emerald),"native plain frame wrong item texture");
					check(child->value_default.Value(e_value_ROT_Y)==rotation(texture)&&child->value_default.Value(e_value_POS_X)==0&&child->value_default.Value(e_value_POS_Y)==1&&child->value_default.Value(e_value_POS_Z)==-4&&child->value_default.Value(e_value_SCA_X)==.5&&child->value_default.Value(e_value_SCA_Y)==.5&&child->value_default.Value(e_value_SCA_Z)==.5,"native plain frame item mount differs");
					check(ds_list_size(child->keyframe_list)==0&&!(child->animated>0),"native plain frame authored generated animation");
					if(apple){check(!appleFrame,"duplicate native apple");appleFrame=frame;}else if(diamond){check(!diamondFrame,"duplicate native diamond");diamondFrame=frame;}else{check(!emeraldFrame,"duplicate native emerald");emeraldFrame=frame;}
					ids[texture]=sid(child)+"/"+sid(temp)+"/"+sid(frame);
				}
				check(appleFrame&&emptyFrame&&emptyCount==1,"native plain frame apple or empty positive missing");
				auto pos=[](const obj_timeline* row){return point3D(row->value_default.Value(e_value_POS_X),row->value_default.Value(e_value_POS_Y),row->value_default.Value(e_value_POS_Z));};
				check(std::abs((pos(appleFrame)-pos(emptyFrame)).GetLength()-6*block_size_)<.001,"native apple and empty frame positions differ");
				if(diamondFrame)check(std::abs((pos(appleFrame)-pos(diamondFrame)).GetLength()-3*block_size_)<.001&&std::abs((pos(emptyFrame)-pos(diamondFrame)).GetLength()-3*block_size_)<.001,"native diamond frame position differs");
				if(emeraldFrame)check(std::abs((pos(appleFrame)-pos(emeraldFrame)).GetLength()-block_size_)<.001&&std::abs((pos(diamondFrame)-pos(emeraldFrame)).GetLength()-2*block_size_)<.001,"native emerald position differs");
				if(QString(stage)=="import")hasExtra=emeraldFrame!=nullptr;else check(hasExtra==bool(emeraldFrame),"native emerald lifecycle presence changed");
				ids["empty"]=sid(emptyFrame);
				const bool exact=frames.size()==3+int(extraRequested)&&items.size()==2+int(extraRequested)&&diamondFrame&&(!extraRequested||emeraldFrame);
				std::fprintf(stderr,"PLAIN_FRAME case=%s stage=%s frames=%d apple=1 diamond=%d empty=1 mount=1 positions=1 source=1 exact=%d\n",label,stage,int(frames.size()),int(diamondFrame!=nullptr),int(exact));std::fflush(stderr);
				if(extraRequested)
				{
					check(appleFrame&&diamondFrame&&frames.size()==3+int(hasExtra)&&items.size()==2+int(hasExtra),"native emerald old item positives differ");
					std::fprintf(stderr,"PLAIN_EMERALD case=%s stage=%s present=%d asset=1 exact=%d\n",label,stage,int(hasExtra),int(exact));std::fflush(stderr);
				}
				check(bytes(source)==sourceBytes,"native plain frame source changed");allExact&=exact;return ids;
			};
			if(phase==0)
			{
				popup_close(scope);project_reset(scope);hasExtra=false;
				const auto folder=QDir(root).filePath(QString("project-")+label);check(QDir().mkpath(folder),"native plain frame folder failed");
				file=QDir(folder).filePath("plain.miproject");source=QDir(root).filePath(QString(label)+(structure?".nbt":".schem"));sourceBytes=bytes(source);
				check((sourceBytes.size()>50*1024)==bool(layout),"native plain frame size class differs");
				QByteArray raw;check(Gzip::Decompress(StringType(source),raw),"native plain frame gzip failed");
				NbtStream input(raw);input.stripNamespace=false;NbtCompound doc(input);auto* sch=structure?&doc:doc.Compound("Schematic");
				if(structure)
				{
					const auto size=sch->List<TAG_INT,NbtInt>("size");check(size.size()==3&&size[0]->value==16&&size[1]->value==26&&size[2]->value==16,"native structure dimensions differ");
					if(layout){const auto palette=sch->List<TAG_STRING,NbtString>("palette");check(palette.size()==1&&palette[0]->value=="minecraft:stone","native compact structure palette differs");}
					else {const auto palette=sch->List<TAG_COMPOUND,NbtCompound>("palette");check(palette.size()==1&&palette[0]->String("Name")=="minecraft:stone","native legacy structure palette differs");}
					const auto blocks=sch->List<TAG_COMPOUND,NbtCompound>("blocks");check(blocks.size()==265+2*int(extraRequested),"native structure block count differs");
					for(auto* block:blocks){const auto pos=block->List<TAG_INT,NbtInt>("pos");check(pos.size()==3&&block->Int("state")==0,"native structure block position/index differs");}
				}
				const auto ents=sch->List<TAG_COMPOUND,NbtCompound>(structure?"entities":"Entities");check(ents.size()==10+2*int(extraRequested)&&sch->Int("DataVersion")== (layout?5009:3700),"native plain source entity/version differs");
				for(int i=0;i<3;++i)
				{
					auto* entity=ents[i];auto* data=entity->Compound(structure?"nbt":"Data");const auto pos=entity->List<TAG_DOUBLE,NbtDouble>(structure?"pos":"Pos");
					if(structure){const auto blockPos=entity->List<TAG_INT,NbtInt>("blockPos");check(blockPos.size()==3&&blockPos[0]->value==5+3*i&&blockPos[1]->value==16&&blockPos[2]->value==10&&!entity->HasKey("Id"),"native structure entity wrapper differs");}
					check((structure||entity->String("Id")=="minecraft:item_frame")&&data->String("id")=="minecraft:item_frame"&&data->GetType("Facing")==TAG_BYTE&&data->Byte("Facing")==3&&pos.size()==3&&pos[0]->value==5.5+3*i&&pos[1]->value==16.5&&pos[2]->value==10.03125,"native plain typed frame source differs");
					if(i<2){auto* stack=data->Compound("Item");const StringType count=layout?"count":"Count";check(stack->String("id")==StringType(i?"minecraft:diamond":"minecraft:apple")&&stack->GetType(count)==(layout?TAG_INT:TAG_BYTE)&&(layout?stack->Int(count):stack->Byte(count))==1&&data->GetType("ItemRotation")==TAG_BYTE&&data->Byte("ItemRotation")==3+2*i,"native plain typed stack source differs");}
					else check(!data->HasKey("Item"),"native empty frame fixture filled");
				}
				if(extraRequested)
				{
					auto* entity=ents[3];auto* data=entity->Compound(structure?"nbt":"Data");const auto pos=entity->List<TAG_DOUBLE,NbtDouble>(structure?"pos":"Pos");
					auto* stack=data->Compound("Item");check(data->String("id")=="minecraft:item_frame"&&data->GetType("Facing")==TAG_BYTE&&data->Byte("Facing")==3&&pos.size()==3&&pos[0]->value==6.5&&pos[1]->value==16.5&&pos[2]->value==10.03125&&stack->String("id")=="minecraft:emerald"&&stack->GetType(layout?"count":"Count")==(layout?TAG_INT:TAG_BYTE)&&(layout?stack->Int("count"):stack->Byte("Count"))==1&&data->GetType("ItemRotation")==TAG_BYTE&&data->Byte("ItemRotation")==7,"native emerald source differs");
				}
				for (int k=3+int(extraRequested);k<ents.size();++k)
				{
					auto* data=ents[k]->Compound(structure?"nbt":"Data");auto* stack=data->Compound("Item");
					if(extraRequested&&k==ents.size()-1)
					{
						const auto stickSlot=minecraft_assets_texture_picker_slot_find(StringType("item/stick"),assets->item_texture_list);
						check(stickSlot>=0&&slotName(stickSlot)=="item/stick"&&data->String("id")=="minecraft:item_frame"&&data->GetType("Facing")==TAG_BYTE&&data->Byte("Facing")==3&&stack->GetType("id")==TAG_STRING&&stack->String("id")=="minecraft:stick"&&stack->GetType(layout?"count":"Count")==(layout?TAG_INT:TAG_BYTE)&&(layout?stack->Int("count"):stack->Byte("Count"))==1,"native unsupported plain stick source/asset differs");
						continue;
					}
					check(stack->GetType("id")==TAG_STRING&&stack->String("id")=="minecraft:diamond","native unsupported typed item source differs");
					if (k-int(extraRequested)==3) check((layout?stack->Int("count"):stack->Byte("Count"))==2,"native count control differs");
					if (k-int(extraRequested)==4) check(stack->GetType(layout?"count":"Count")!=(layout?TAG_INT:TAG_BYTE),"native count type control differs");
					if (k-int(extraRequested)==5) check(stack->GetType(layout?"components":"tag")==TAG_COMPOUND&&stack->Compound(layout?"components":"tag")->String("test")=="x","native custom stack control differs");
					if (k-int(extraRequested)==6) check(data->String("id")=="minecraft:glow_item_frame","native glow control differs");
					if (k-int(extraRequested)==7) check(data->Byte("Invisible")==1,"native invisible control differs");
				}
				global::_app->project_folder=StringType(folder);global::_app->project_file=StringType(file);global::_app->project_name=StringType("plain frames");project_reset_loaded(scope);
				templates=Object::GetAll(ID_obj_template).size();timelines=Object::GetAll(ID_obj_timeline).size();resources=Object::GetAll(ID_obj_resource).size();historyBefore=app->history_amount;
				check(asset_load(scope,StringType(source))&&app->history_amount==historyBefore+1,"native plain frame import failed");
				auto* res=liveResource();check(bool(res->ready)==!bool(layout)&&(layout?res->scenery_import_hobj==app->history.Value(0).ToInt():res->scenery_import_hobj==null_),"native plain frame initial async ownership differs");phase=1;
			}
			else if(phase==1)
			{
				if(!scene()||!liveResource()->ready)return true;
				if(structure)check(liveResource()->scenery_structure>0,"native vanilla structure importer was not selected");
				observe("import");
				std::fprintf(stderr,"PLAIN_FRAME_FORMAT case=%s kind=%s typed=1 source=1\n",label,structure?"structure":"sponge");std::fflush(stderr);
				if(extraRequested){std::fprintf(stderr,"PLAIN_EMERALD_UNSUPPORTED case=%s stick_asset=1 skipped=1\n",label);std::fflush(stderr);}
				action_toolbar_undo(scope);check(!scene()&&Object::GetAll(ID_obj_template).size()==templates&&Object::GetAll(ID_obj_timeline).size()==timelines&&Object::GetAll(ID_obj_resource).size()==resources,"native plain frame undo object counts differ");
				std::fprintf(stderr,"PLAIN_FRAME_UNDO case=%s counts=1\n",label);std::fflush(stderr);action_toolbar_redo(scope);phase=2;
			}
			else if(phase==2)
			{
				if(!scene()||!liveResource()->ready)return true;savedIds=observe("redo");check(project_save(scope),"native plain frame save failed");check(project_load(scope,StringType(file),true),"native plain frame reopen failed");phase=3;
			}
			else if(phase==3)
			{
				if(!scene()||!liveResource()->ready)return true;check(observe("reopen")==savedIds,"native plain frame saved IDs differ");
				std::fprintf(stderr,"PLAIN_FRAME_REOPEN case=%s ids=1 source=1\n",label);std::fflush(stderr);
				auto* owner=ObjTypeOpt(obj_template,scene()->temp.ToInt());
				check(owner&&owner->generated_frame_templates.size()==names().size(),"native plain frame association size differs");
				for(const auto& name:names())check(owner->generated_frame_templates.value(name.mid(5))==savedIds[name].split('/').at(1),"native plain frame association differs");
				auto live=[](const QString& id){return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt());};
				auto* apple=live(savedIds["item/apple"].split('/').at(0));check(apple,"native generated apple missing");
				auto* manual=new obj_template;
				manual->creator=app->id;manual->type=e_temp_type_ITEM;manual->name=StringType("authored diamond");
				manual->item_tex=project_pack_res;manual->item_tex_material=project_pack_res;manual->item_tex_normal=project_pack_res;manual->item_slot=diamondSlot;manual->item_3d=true;manual->item_bounce=false;manual->item_spin=false;manual->item_face_camera=false;
				temp_update(ScopeAny(manual->id));temp_add_lists(ScopeAny(manual->id));
				auto* child=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(manual->id)));
				check(child&&manual->item_vbuffer!=null_,"native authored diamond missing");tl_set_parent(ScopeAny(child->id),apple->parent);
				authoredId=sid(child);authoredTemplateId=sid(manual);
				check(child->generated_attachment_owner.isEmpty()&&!SceneryAttachment::Owner(child),"native authored diamond wrongly generated");
				auto* res=liveResource();global::res_edit=res->id;
				action_res_block_settings(scope,false,ArrType::From({}),res->scenery_integrity,res->scenery_palette,res->scenery_randomize,res->scenery_filter_enabled,res->scenery_filter_mode,array_copy_1d(res->scenery_filter_array));phase=4;
			}
			else if(phase==4)
			{
				update();auto* child=ObjTypeOpt(obj_timeline,save_id_find(StringType(authoredId)).ToInt());
				check(child&&child->parent==scene()->id&&!SceneryAttachment::Owner(child),"native authored diamond was not preserved on filter");
				for(const auto& name:names())check(save_id_find(StringType(savedIds[name].split('/').at(0))).ToInt()==null_,"native generated item survived filter");
				action_toolbar_undo(scope);phase=5;
			}
			else if(phase==5)
			{
				check(observe("filter-undo")==savedIds,"native mixed filter undo differs");
				action_toolbar_redo(scope);phase=6;
			}
			else if(phase==6)
			{
				update();auto* res=liveResource();global::res_edit=res->id;
				action_res_block_settings(scope,true,ArrType::From({}),res->scenery_integrity,res->scenery_palette,res->scenery_randomize,res->scenery_filter_enabled,res->scenery_filter_mode,array_copy_1d(res->scenery_filter_array));phase=7;
			}
			else if(phase==7)
			{
				const auto regenerated=observe("re-extract");
				for(const auto& name:names())check(regenerated[name].split('/').at(0)!=savedIds[name].split('/').at(0)&&regenerated[name].split('/').at(1)==savedIds[name].split('/').at(1),"native mixed re-extract did not reuse template");
				savedIds=regenerated;
				auto* original=scene();const auto treeBefore=Object::GetAll(ID_obj_timeline);
				tl_deselect_all();tl_select(ScopeAny(original->id));global::list_item_value=null_;action_tl_duplicate(scope);update();
				QMap<QString,QString> copied;
				auto verifyCopy=[&]{
					obj_timeline* duplicate=nullptr;
					for(IntType id:Object::GetAll(ID_obj_timeline)) if(std::find(treeBefore.begin(),treeBefore.end(),id)==treeBefore.end()) if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY){check(!duplicate,"native duplicate scenery ambiguous");duplicate=row;}
					check(duplicate&&duplicate->temp==original->temp,"native mixed duplicate root missing");QMap<QString,QString> ids;
					for(IntType id:Object::GetAll(ID_obj_timeline)) if(std::find(treeBefore.begin(),treeBefore.end(),id)==treeBefore.end()) if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_ITEM) if(auto* frame=SceneryAttachment::Owner(row);frame&&frame->part_of==duplicate->id)
					{
						auto* temp=ObjTypeOpt(obj_template,row->temp.ToInt());check(temp,"native mixed duplicate item template missing");const auto name=slotName(temp->item_slot.ToInt());
						check(savedIds.contains(name)&&!ids.contains(name)&&sid(temp)==savedIds[name].split('/').at(1)&&sid(frame)!=savedIds[name].split('/').at(2)&&sid(row)!=savedIds[name].split('/').at(0),"native mixed duplicate owner/template differs");
						ids[name]=sid(row)+"/"+sid(frame);
					}
					check(ids.size()==names().size(),"native mixed duplicate missing items");if(copied.isEmpty())copied=ids;else check(copied==ids,"native mixed duplicate redo IDs differ");
				};
				verifyCopy();action_toolbar_undo(scope);check(Object::GetAll(ID_obj_timeline).size()==treeBefore.size(),"native mixed duplicate undo leaked items");action_toolbar_redo(scope);update();verifyCopy();action_toolbar_undo(scope);
				check(observe("duplicate-undo")==savedIds,"native original mixed ownership changed");
				check(project_save(scope)&&project_load(scope,StringType(file),true),"native mixed final reopen failed");phase=8;
			}
			else if(phase==8)
			{
				if(!scene()||!liveResource()->ready)return true;check(observe("final-reopen")==savedIds,"native mixed final IDs changed");
				const auto* child=ObjTypeOpt(obj_timeline,save_id_find(StringType(authoredId)).ToInt());
				check(child&&child->parent==scene()->id&&!SceneryAttachment::Owner(const_cast<obj_timeline*>(child))&&sid(ObjTypeOpt(obj_template,child->temp.ToInt()))==authoredTemplateId,"native mixed authored diamond changed or lost");
				std::fprintf(stderr,"PLAIN_FRAME_EXTENDED case=%s filter=1 reextract=1 duplicate=1 authored=1 reopen=1 negatives=1\n",label);std::fflush(stderr);
				originalSceneId=sid(scene());copiedSceneId.clear();copiedAuthoredId.clear();copiedAuthoredTemplateId.clear();remappedIds.clear();
				rigPath=QDir(QFileInfo(file).absolutePath()).filePath("mixed-frame.miobject");check(!QFileInfo::exists(rigPath),"mixed frame rig already exists");
				global::save_folder=filename_dir(StringType(rigPath));global::load_folder=global::_app->project_folder;
				project_save_start(StringType(rigPath),false);tl_save(ScopeAny(scene()->id));project_save_objects(scope);project_save_done();
				rigBytes=bytes(rigPath);const auto rig=QJsonDocument::fromJson(rigBytes).object();
				QMap<QString,QString> associations;QSet<QString> templatesSaved,childrenSaved;
				for(const auto& entry:rig["templates"].toArray())
				{
					const auto row=entry.toObject();templatesSaved.insert(row["id"].toString());
					if(row.contains("generated_apple_template")) { check(associations.isEmpty(),"multiple mixed rig scenery links");associations["apple"]=row["generated_apple_template"].toString();
						const auto extra=row["generated_frame_templates"].toObject();check(extra.size()==names().size()-1&&extra.contains("diamond"),"mixed rig generic map differs");for(auto it=extra.begin();it!=extra.end();++it)associations[it.key()]=it.value().toString(); }
				}
				for(const auto& entry:rig["timelines"].toArray())
				{
					const auto row=entry.toObject();const auto id=row["id"].toString();
					for(const auto& name:names()) if(id==savedIds[name].split('/').at(0))
					{
						check(row["generated_attachment_owner"].toString()==savedIds[name].split('/').at(2),"mixed rig child owner omitted");childrenSaved.insert(id);
					}
					if(id==authoredId) check(!row.contains("generated_attachment_owner"),"mixed rig authored provenance appeared");
				}
				check(childrenSaved.size()==names().size()&&associations.size()==names().size()&&templatesSaved.contains(authoredTemplateId),"mixed rig linked templates omitted");
				for(const auto& name:names())check(associations[name.mid(5)]==savedIds[name].split('/').at(1)&&templatesSaved.contains(associations[name.mid(5)]),"mixed rig item template omitted");
				std::fprintf(stderr,"PLAIN_RIG_EXPORT case=%s links=%d children=%d authored=1 source=1\n",label,int(names().size()),int(names().size()));std::fflush(stderr);
				rigBeforeHistory=app->history_amount-app->history_pos;rigBeforeTimelines=Object::GetAll(ID_obj_timeline).size();rigBeforeTemplates=Object::GetAll(ID_obj_template).size();
				check(asset_load(scope,StringType(rigPath))&&app->history_amount==rigBeforeHistory+1,"mixed selected-object import failed");phase=9;
			}
			else if(phase>=9 && phase<=11)
			{
				update();auto live=[](const QString& id){return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt());};
				auto tpl=[](const QString& id){return ObjTypeOpt(obj_template,save_id_find(StringType(id)).ToInt());};
				auto* original=live(originalSceneId);obj_timeline* copy=nullptr;
				for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id);row&&row->type==e_tl_type_SCENERY&&sid(row)!=originalSceneId){check(!copy,"mixed rig duplicate roots ambiguous");copy=row;}
				if(!original||!copy)return true;
				auto* copiedOwner=ObjTypeOpt(obj_template,copy->temp.ToInt());auto* originalOwner=ObjTypeOpt(obj_template,original->temp.ToInt());
				const auto* copiedResource=copiedOwner?ObjTypeOpt(obj_resource,copiedOwner->scenery.ToInt()):nullptr;
				const auto* originalResource=originalOwner?ObjTypeOpt(obj_resource,originalOwner->scenery.ToInt()):nullptr;
				if(!copiedResource||!originalResource||!copiedResource->ready||!originalResource->ready)return true;
				check(copiedOwner->generated_frame_templates.size()==names().size() && originalOwner->generated_frame_templates.size()==names().size(),"mixed rig links missing");
				QMap<QString,QString> ids;QString manual,manualTemplate;int copiedFrames=0;
				for(IntType id:Object::GetAll(ID_obj_timeline))if(auto* row=ObjTypeOpt(obj_timeline,id))
				{
					if(row->part_of==copy->id&&row->type==e_tl_type_SPECIAL_BLOCK&&row->model_name==StringType("item_frame"))++copiedFrames;
					if(row->type!=e_tl_type_ITEM)continue;
					if(auto* frame=SceneryAttachment::Owner(row);frame&&frame->part_of==copy->id)
					{
						auto* temp=ObjTypeOpt(obj_template,row->temp.ToInt());check(temp,"mixed rig copied item template missing");
						const auto name=slotName(temp->item_slot.ToInt());check(savedIds.contains(name)&&!ids.contains(name)&&name!="empty","mixed rig unexpected copied item");
						const auto old=savedIds[name].split('/');const auto shortName=name.mid(5);
						check(sid(row)!=old.at(0)&&sid(temp)!=old.at(1)&&sid(frame)!=old.at(2)&&row->generated_attachment_owner==sid(frame)&&SceneryAttachment::LinkedItem(copiedOwner,shortName)==temp&&temp->count==1&&row->value_default.Value(e_value_ROT_Y)==rotation(name)&&temp->item_vbuffer!=null_&&row->part_of==null_&&row->parent==DsList(frame->part_list).Value(0),"mixed rig copied item remap/mount differs");
						ids[name]=sid(row)+"/"+sid(temp)+"/"+sid(frame);
					}
					else if(row->parent==copy->id)
					{
						check(manual.isEmpty()&&row->generated_attachment_owner.isEmpty()&&sid(row)!=authoredId,"mixed rig copied authored item invalid");
						auto* temp=ObjTypeOpt(obj_template,row->temp.ToInt());check(temp&&sid(temp)!=authoredTemplateId&&slotName(temp->item_slot.ToInt())=="item/diamond","mixed rig copied authored template invalid");manual=sid(row);manualTemplate=sid(temp);
					}
				}
				check(copiedFrames==names().size()+1&&ids.size()==names().size()&&!manual.isEmpty()&&bytes(rigPath)==rigBytes&&bytes(source)==sourceBytes,"mixed rig copy/source inventory differs");
				for(const auto& name:names())
				{
					const auto old=savedIds[name].split('/');auto* child=live(old.at(0));auto* temp=tpl(old.at(1));auto* frame=live(old.at(2));
					check(child&&temp&&frame&&SceneryAttachment::Owner(child)==frame&&frame->part_of==original->id&&child->temp==temp->id&&temp->count==1&&SceneryAttachment::LinkedItem(originalOwner,QString(name).mid(5))==temp,"mixed rig original ownership changed");
				}
				check(live(authoredId)&&live(authoredId)->parent==original->id&&!SceneryAttachment::Owner(live(authoredId))&&sid(ObjTypeOpt(obj_template,live(authoredId)->temp.ToInt()))==authoredTemplateId,"mixed rig original authored item changed");
				if(phase==9){remappedIds=ids;copiedSceneId=sid(copy);copiedAuthoredId=manual;copiedAuthoredTemplateId=manualTemplate;}
				else check(remappedIds==ids&&copiedSceneId==sid(copy)&&copiedAuthoredId==manual&&copiedAuthoredTemplateId==manualTemplate,"mixed rig redo/reopen IDs differ");
				if(phase==9)
				{
					action_toolbar_undo(scope);
					check(!live(copiedSceneId)&&!live(copiedAuthoredId)&&!tpl(copiedAuthoredTemplateId)&&Object::GetAll(ID_obj_timeline).size()==rigBeforeTimelines&&Object::GetAll(ID_obj_template).size()==rigBeforeTemplates,"mixed rig undo leaked copy");
					for(auto it=ids.cbegin();it!=ids.cend();++it){const auto saved=it.value().split('/');check(!live(saved.at(0))&&!tpl(saved.at(1))&&!live(saved.at(2)),"mixed rig undo leaked item");}
					check(observe("rig-undo")==savedIds,"mixed rig undo changed original");
					action_toolbar_redo(scope);phase=10;return true;
				}
				if(phase==10)
				{
					std::fprintf(stderr,"PLAIN_RIG_REDO case=%s linked=%d remapped=%d children=%d authored=1 original=1 source=1\n",label,int(names().size()),int(names().size()),int(names().size()));std::fflush(stderr);
					check(project_save(scope)&&project_load(scope,StringType(file),true),"mixed rig copied project reopen failed");phase=11;return true;
				}
				std::fprintf(stderr,"PLAIN_RIG_REOPEN case=%s linked=%d remapped=%d children=%d authored=1 original=1 source=1\n",label,int(names().size()),int(names().size()),int(names().size()));std::fflush(stderr);
				if(!layout){layout=1;phase=0;return true;}
				std::fprintf(stderr,"PLAIN_FRAME_RESULT exact=%d\n",int(allExact));std::fflush(stderr);
				check(allExact,extraRequested?"native plain emerald frame unsupported":"native plain diamond frame unsupported");phase=-1;std::fprintf(stderr,"native plain frame actual import and lifecycle exact passed\n");std::fflush(stderr);qApp->exit(0);
			}
		}
		catch(const QString& error){phase=-1;std::fprintf(stderr,"native plain frame failed: %s\n",qPrintable(error));std::fflush(stderr);qApp->exit(1);}
		catch(const std::exception& error){phase=-1;std::fprintf(stderr,"native plain frame failed: %s\n",error.what());std::fflush(stderr);qApp->exit(1);}
		return true;
	}

static bool RunNativeFilledFrameTest()
	{
		static const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_FILLED_FRAME_ROOT");
		static const bool generatedMode=true;
		static QElapsedTimer deadline;
		static int phase=0, layout=0, historyBefore=0;
		static IntType importHistory=null_, templateCount=0, timelineCount=0, resourceCount=0;
		static QString file, source, authoredTemplate, authoredItem, generatedTemplate, generatedItem, generatedParent;
		static QString generatedOwner, attachedTemplate, attachedItem;
		static QString beforeRename;
		static QString rigPath, originalSceneId, remappedSceneId, remappedFrameId, remappedItemId, remappedTemplateId;
		static IntType rigBeforeHistory=0, rigBeforeTimelines=0, rigBeforeTemplates=0;
		static QByteArray rigBytes;
		static QByteArray sourceBytes;
		if (root.isEmpty()) return false;
		if (phase<0) return true;
		if (!deadline.isValid()) deadline.start();
		auto check=[](bool ok,const QString& error) { if (!ok) throw error; };
		auto bytes=[](const QString& path) {
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly)) throw QString("cannot read owned fixture: ")+path;
			return f.readAll();
		};
		auto live=[](const QString& id) { return ObjTypeOpt(obj_timeline,save_id_find(StringType(id)).ToInt()); };
		auto tpl=[](const QString& id) { return ObjTypeOpt(obj_template,save_id_find(StringType(id)).ToInt()); };
		auto sid=[](const auto* obj) { return obj->save_id.ToStr().QStr(); };
		try
		{
			check(deadline.elapsed()<180000,"native scenery ownership timeout");
			if (!global::_app || !Region::loader || global::mc_res==null_ || !World::preview) return true;
			const auto* mcRes=ObjTypeOpt(obj_resource,global::mc_res.ToInt());
			if (!mcRes || !mcRes->ready) return true;
			auto* app=global::_app;
			const auto* currentPopup=ObjTypeOpt(obj_popup,app->popup_current);
			const auto* loadPopup=ObjTypeOpt(obj_popup,app->popup_loading);
			const bool loading=load_active();
			const IntType queued=ds_priority_size(global::load_queue);
			const bool blocked=currentPopup && currentPopup->block>0;
			if (loading || queued>0 || app->popup_current==app->popup_loading || blocked ||
				app->window_state!="" || app->window_busy!="")
			{
				const obj_resource* res=nullptr;
				if (phase>0)
					for (IntType id:Object::GetAll(ID_obj_timeline))
						if (const auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY)
						{
							const auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());
							if (owner && owner->type==e_temp_type_SCENERY)
								res=ObjTypeOpt(obj_resource,owner->scenery.ToInt());
							break;
						}
				if (res && !res->ready && (phase==1 || phase==2))
					check(res->scenery_import_hobj==importHistory,"pending native import lost its exact owning history");
				static int busyLayout=-1,busyPhase=-1;
				static qint64 lastBusy=-5000;
				const auto elapsed=deadline.elapsed();
				if (busyLayout!=layout || busyPhase!=phase || elapsed-lastBusy>=5000)
				{
					std::fprintf(stderr,"native ownership idle gate layout=%d phase=%d elapsed_ms=%lld ready=%d owner=%lld stage=%s active=%d queued=%lld popup=%lld blocked=%d popup_ani=%.6f popup_type=%s state=%s busy=%s load_object=%lld load_script=%lld\n",
						layout,phase,static_cast<long long>(elapsed),res?int(res->ready):-1,
						static_cast<long long>(res?res->scenery_import_hobj.ToInt():null_),res?qPrintable(res->load_stage.QStr()):"-",
						int(loading),static_cast<long long>(queued),static_cast<long long>(app->popup_current),int(blocked),
						VarType(app->popup_ani).ToReal(),qPrintable(app->popup_ani_type.QStr()),qPrintable(app->window_state.QStr()),
						qPrintable(app->window_busy.ToStr().QStr()),static_cast<long long>(loadPopup?loadPopup->load_object:null_),
						static_cast<long long>(loadPopup?loadPopup->load_script:null_));
					std::fflush(stderr);
					busyLayout=layout;
					busyPhase=phase;
					lastBusy=elapsed;
				}
				return true;
			}
			ScopeAny scope(global::_app->id);
			auto* assets=ObjTypeOpt(obj_minecraft_assets,global::mc_assets);
			check(assets,"native item assets missing");
			const auto slot=minecraft_assets_texture_picker_slot_find(StringType("item/apple"),assets->item_texture_list);
			check(slot>=0,"native apple slot missing");
			const auto decoded=minecraft_assets_texture_picker_slot_decode(slot,assets->item_texture_list);
			check(decoded.Value(0)>=0 && DsList(assets->item_texture_list.Value(decoded.Value(0))).Value(decoded.Value(1))==StringType("item/apple"),
				"native item slot does not resolve to apple");
			auto scene=[&]() -> obj_timeline* {
				obj_timeline* found=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY)
					{
						check(!found,"unexpected second scenery root");
						found=t;
					}
				return found;
			};
			auto sceneryResource=[&]() -> obj_resource* {
				auto* t=scene();
				check(t,"native scenery root absent");
				auto* owner=ObjTypeOpt(obj_template,t->temp.ToInt());
				check(owner && owner->type==e_temp_type_SCENERY,"native scenery template absent");
				auto* res=ObjTypeOpt(obj_resource,owner->scenery.ToInt());
				check(res && res->type==e_res_type_SCHEMATIC,"native scenery resource absent");
				return res;
			};
			auto painting=[&]() -> obj_timeline* {
				auto* t=scene();
				if (!t) return nullptr;
				obj_timeline* found=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* part=ObjTypeOpt(obj_timeline,id);part && part->part_of==t->id &&
						part->type==e_tl_type_SPECIAL_BLOCK && part->model_name==StringType("item_frame"))
					{
						check(!found && state_vars_get_value(part->model_state,StringType("variant"))==StringType("item_frame"),
							"native painting not uniquely materialized");
						found=part;
					}
				return found;
			};
			auto modelPart=[&]() -> obj_timeline* {
				auto* p=painting();
				check(p && p->part_list!=null_ && ds_list_size(p->part_list)==1,"native actual painting part absent");
				auto* part=ObjTypeOpt(obj_timeline,DsList(p->part_list).Value(0).ToInt());
				check(part && part->part_of==p->id && part->type==e_tl_type_MODEL_PART,"native actual model part invalid");
				return part;
			};
			auto update=[&] {
				tl_update_list(scope);
				tl_update_matrix(scope);
				project_update_counts();
				app_update_animate(scope,false,null_,true);
			};
			auto checkUiSelection=[&](obj_timeline* expected) {
				const auto* frameEditor=ObjTypeOpt(obj_tab,global::_app->frame_editor);
				const auto* timelineEditor=ObjTypeOpt(obj_tab,global::_app->timeline_editor);
				const auto* transform=frameEditor?ObjTypeOpt(obj_category,frameEditor->transform):nullptr;
				check(frameEditor && timelineEditor && transform,"native frame/timeline editor state absent");
				int selected=0;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (const auto* t=ObjTypeOpt(obj_timeline,id);t && t->selected>0)
						++selected;
				if (expected)
					check(selected==1 && expected->selected>0 && global::tl_edit==expected->id &&
						global::tl_edit_amount==1 && frameEditor->show>0 && timelineEditor->show>0 &&
						transform->enabled>0 && transform->show>0,"selected generated item frame editor not actually open");
				else
					check(selected==0 && global::tl_edit==null_ && global::tl_edit_amount==0 && global::tl_focus==null_ &&
						!(frameEditor->show>0) && !(timelineEditor->show>0) &&
						!(transform->enabled>0) && !(transform->show>0),"removed generated selection left stale frame editor state");
			};
			auto makeApple=[&](const QString& name,IntType parent,QString& templateId,QString& itemId) {
				auto* t=new obj_template;
				t->creator=global::_app->id;
				t->type=e_temp_type_ITEM;
				t->name=StringType(name);
				t->item_tex=project_pack_res;
				t->item_tex_material=project_pack_res;
				t->item_tex_normal=project_pack_res;
				t->item_slot=slot;
				t->item_3d=true;
				t->item_bounce=false;
				t->item_spin=false;
				t->item_face_camera=false;
				temp_update(ScopeAny(t->id));
				auto* item=ObjTypeOpt(obj_timeline,temp_animate(ScopeAny(t->id)));
				check(item && item->has_temp && item->temp==t->id && item->part_of==null_ &&
					item->type==e_tl_type_ITEM && t->item_vbuffer!=null_,"native real item template creation failed");
				temp_add_lists(ScopeAny(t->id));
				tl_set_parent(ScopeAny(item->id),parent);
				templateId=sid(t);
				itemId=sid(item);
				update();
				check(t->count==1 && item->parent==parent,"ordinary item ownership/parent mismatch");
			};
			auto verifyApple=[&](const QString& templateId,const QString& itemId,IntType parent) {
				auto* t=tpl(templateId);
				auto* item=live(itemId);
				check(t && item && item->temp==t->id && item->parent==parent && item->part_of==null_ &&
					t->type==e_temp_type_ITEM && t->item_slot==slot && t->item_tex==project_pack_res &&
					t->item_3d>0 && t->item_vbuffer!=null_ && t->count==1,"real ordinary apple ownership changed");
			};
			auto findGenerated=[&] {
				auto* root=painting();
				check(root,"actual filled frame absent");
				auto* owner=ObjTypeOpt(obj_template,scene()->temp.ToInt());
				check(owner && SceneryAttachment::ValidOwnerId(owner->generated_frame_templates.value("apple")),"generated template link missing");
				auto* itemTemplate=SceneryAttachment::LinkedItem(owner,"apple");
				check(itemTemplate && sid(itemTemplate)==owner->generated_frame_templates.value("apple") && itemTemplate->count==1 &&
					itemTemplate->item_slot==slot && itemTemplate->item_vbuffer!=null_,"actual apple template absent");
				obj_timeline* child=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && SceneryAttachment::Owner(t)==root)
					{
						check(!child,"more than one generated apple child");
						child=t;
					}
				check(child && child->temp==itemTemplate->id && child->parent==modelPart()->id && child->part_of==null_ &&
					!(child->animated>0) && ds_list_size(child->keyframe_list)==0 &&
					child->value_default.Value(e_value_ROT_Y)==-135 &&
					child->value_default.Value(e_value_POS_X)==0 && child->value_default.Value(e_value_POS_Y)==1 &&
					child->value_default.Value(e_value_POS_Z)==-4 &&
					child->value_default.Value(e_value_SCA_X)==.5 && child->value_default.Value(e_value_SCA_Y)==.5 &&
					child->value_default.Value(e_value_SCA_Z)==.5,"actual apple mounting differs");
				return child;
			};
			auto recorded=[&](const QString& id,IntType expectedPosition=0,IntType extra=0) {
				auto* h=ObjTypeOpt(obj_history,importHistory);
				check(h && h->script==ID_action_lib_scenery_load && global::_app->history_pos==expectedPosition &&
					global::_app->history.Value(expectedPosition)==h->id && global::_app->history_amount==historyBefore+1+extra,"wrong owning native import action");
				check(SceneryAttachment::Recorded(h,StringType(id)) &&
					!SceneryAttachment::Recorded(h,StringType(authoredTemplate)) &&
					!SceneryAttachment::Recorded(h,StringType(authoredItem)),"actual import history missing generated template or contains authored objects");
			};
			auto filter=[&](bool extract) {
				auto* res=sceneryResource();
				global::res_edit=res->id;
				action_res_block_settings(scope,BoolType(extract),ArrType::From({}),res->scenery_integrity,res->scenery_palette,
					res->scenery_randomize,res->scenery_filter_enabled,res->scenery_filter_mode,
					array_copy_1d(res->scenery_filter_array));
			};
			const char* label=layout?"async":"sync";
			static int waitingLayout=-1, waitingPhase=-1;
			if (phase>0 && phase<9)
			{
				auto* current=scene();
				if (!current)
				{
					check(phase==3 || phase==8,"native scenery root missing before pending phase");
					if (waitingLayout!=layout || waitingPhase!=phase)
					{
						std::fprintf(stderr,"native ownership %s phase=%d waiting for reopened scenery root\n",label,phase);
						std::fflush(stderr);
						waitingLayout=layout;
						waitingPhase=phase;
					}
					return true;
				}
				auto* res=sceneryResource();
				const bool importPhase=phase==1 || phase==2;
				if (!res->ready || importPhase)
				{
					if (res->ready || waitingLayout!=layout || waitingPhase!=phase)
					{
						std::fprintf(stderr,"native ownership %s phase=%d ready=%d owner=%lld expected_owner=%lld history_top=%lld history_pos=%lld stage=%s popup_ani=%.6f popup_type=%s busy=%s\n",
							label,phase,int(res->ready),static_cast<long long>(res->scenery_import_hobj.ToInt()),
							static_cast<long long>(importHistory),
							static_cast<long long>(global::_app->history_amount>0?global::_app->history.Value(0).ToInt():null_),
							static_cast<long long>(global::_app->history_pos),qPrintable(res->load_stage.QStr()),
							VarType(global::_app->popup_ani).ToReal(),qPrintable(global::_app->popup_ani_type.QStr()),qPrintable(global::_app->window_busy.ToStr().QStr()));
						std::fflush(stderr);
						waitingLayout=layout;
						waitingPhase=phase;
					}
					if (!res->ready)
					{
						if (importPhase)
							check(res->scenery_import_hobj==importHistory,"pending native import lost its exact owning history");
						return true;
					}
					if (importPhase)
						check(res->scenery_import_hobj==null_,"completed native import retained owning history pointer");
				}
			}
			if (phase==0)
			{
				popup_close(scope);
				project_reset(scope);
				const QString folder=QDir(root).filePath(QString("project-")+label);
				check(QDir().mkpath(folder),"cannot create owned project");
				file=QDir(folder).filePath("ownership.miproject");
				source=QDir(root).filePath(QString(label)+".schem");
				sourceBytes=bytes(source);
				check((sourceBytes.size()>50*1024)==bool(layout),"unexpected fixture size class");
				global::_app->project_folder=StringType(folder);
				global::_app->project_file=StringType(file);
				global::_app->project_name=StringType("ownership");
				makeApple("authored apple",global::_app->id,authoredTemplate,authoredItem);
				project_reset_loaded(scope);
				templateCount=Object::GetAll(ID_obj_template).size();
				timelineCount=Object::GetAll(ID_obj_timeline).size();
				resourceCount=Object::GetAll(ID_obj_resource).size();
				historyBefore=global::_app->history_amount;
				check(asset_load(scope,StringType(source)) && global::_app->history_amount==historyBefore+1,
					"native scenery import action failed");
				importHistory=global::_app->history.Value(0).ToInt();
				auto* res=sceneryResource();
				check(bool(res->ready)==!bool(layout) &&
					(layout?res->scenery_import_hobj==importHistory:res->scenery_import_hobj==null_),
					"native synchronous/asynchronous initial import ownership differs");
				std::fprintf(stderr,"native ownership %s initial ready=%d import_history=%lld\n",label,int(res->ready),static_cast<long long>(importHistory));
				phase=1;
			}
			else if (phase==1)
			{
				auto* res=sceneryResource();
				check(res->ready && res->scenery_import_hobj==null_,"completed import ownership pointer differs");
				auto* part=modelPart();
				auto* generated=findGenerated();
				generatedTemplate=ObjTypeOpt(obj_template,scene()->temp.ToInt())->generated_frame_templates.value("apple");
				generatedItem=sid(generated);
				recorded(generatedTemplate);
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				beforeRename=live(authoredItem)->name.ToStr().QStr();
				tl_deselect_all();
				tl_select(ScopeAny(live(authoredItem)->id));
				action_tl_name(scope,StringType("later authored rename"));
				check(global::_app->history_amount==historyBefore+2 && live(authoredItem)->name==StringType("later authored rename"),
					"later independent history not recorded");
				action_toolbar_undo(scope);
				check(global::_app->history_pos==1 && live(authoredItem)->name==StringType(beforeRename) &&
					sid(findGenerated())==generatedItem,"undo later action altered the import");
				action_toolbar_undo(scope);
				check(global::_app->history_pos==2 && !scene() && !tpl(generatedTemplate) && !live(generatedItem) &&
					Object::GetAll(ID_obj_template).size()==templateCount && Object::GetAll(ID_obj_timeline).size()==timelineCount &&
					Object::GetAll(ID_obj_resource).size()==resourceCount,"explicitly registered template undo leaked or removed unrelated state");
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				check(bytes(source)==sourceBytes,"native import undo altered source");
				std::fprintf(stderr,"native filled frame %s actual import one undo restores exact object counts\n",label);
				action_toolbar_redo(scope);
				phase=2;
			}
			else if (phase==2)
			{
				check(sceneryResource()->ready && global::_app->history_pos==1,"native scenery redo failed");
				auto* part=modelPart();
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				auto* generated=findGenerated();
				generatedTemplate=ObjTypeOpt(obj_template,scene()->temp.ToInt())->generated_frame_templates.value("apple");
				generatedItem=sid(generated);
				generatedParent=sid(part);
				generatedOwner=sid(painting());
				recorded(generatedTemplate,1,1);
				check(generated->generated_attachment_owner==generatedOwner && live(authoredItem)->name==StringType(beforeRename),"actual older redo ownership or unrelated name lost");
				action_toolbar_redo(scope);
				check(global::_app->history_pos==0 && live(authoredItem)->name==StringType("later authored rename") &&
					sid(findGenerated())==generatedItem,"later redo changed older import");
				std::fprintf(stderr,"native filled frame %s older import history slot and later independent replay exact\n",label);
				std::fprintf(stderr,"native filled frame %s redo regenerated actual apple\n",label);
				check(project_save(scope),"native ownership save failed");
				if (generatedMode)
				{
					const auto rows=QJsonDocument::fromJson(bytes(file)).object()["timelines"].toArray();
					int owners=0;
					for (const auto& entry:rows)
					{
						const auto row=entry.toObject();
						if (row.contains("generated_attachment_owner"))
						{
							check(row["id"].toString()==generatedItem && row["generated_attachment_owner"].toString()==generatedOwner,
								"unexpected serialized generated ownership");
							++owners;
						}
					}
					check(owners==1,"missing exact generated ownership serialization");
				}
				check(project_load(scope,StringType(file),true),"native ownership reopen failed");
				phase=3;
			}
			else if (phase==3)
			{
				update();
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				auto* part=modelPart();
				check(sid(part)==generatedParent,"native saved parent identity changed");
				verifyApple(generatedTemplate,generatedItem,part->id);
				if (generatedMode)
				{
					auto* item=live(generatedItem);
					check(item->generated_attachment_owner==generatedOwner && SceneryAttachment::Owner(item)==painting() &&
						live(authoredItem)->generated_attachment_owner.isEmpty(),"generated ownership roundtrip differs");
					{
						const auto oldIds=Object::GetAll(ID_obj_timeline);
						const auto sceneId=sid(scene());
						const auto activeHistory=global::_app->history_amount-global::_app->history_pos;
						QString copiedSceneId,copiedFrameId,copiedItemId;
						auto verifyCopy=[&] {
							obj_timeline *copyScene=nullptr,*copyFrame=nullptr,*copyItem=nullptr;
							for (IntType id:Object::GetAll(ID_obj_timeline))
								if (!oldIds.contains(id))
									if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY)
									{
										check(!copyScene,"more than one scenery duplicate");
										copyScene=t;
									}
							check(copyScene && copyScene->temp==live(sceneId)->temp,"duplicate scenery template mismatch");
							for (IntType id:Object::GetAll(ID_obj_timeline))
								if (!oldIds.contains(id))
									if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SPECIAL_BLOCK &&
										t->model_name==StringType("item_frame") && t->part_of==copyScene->id)
									{
										check(!copyFrame,"more than one duplicate frame");
										copyFrame=t;
									}
							check(copyFrame && sid(copyFrame)!=generatedOwner,"duplicate frame owner ID not remapped");
							for (IntType id:Object::GetAll(ID_obj_timeline))
								if (!oldIds.contains(id))
									if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_ITEM && SceneryAttachment::Owner(t)==copyFrame)
									{
										check(!copyItem,"more than one generated duplicate item");
										copyItem=t;
									}
							check(copyItem && copyItem->temp==tpl(generatedTemplate)->id && copyItem->generated_attachment_owner==sid(copyFrame) &&
								copyItem->part_of==null_ && copyItem->value_default.Value(e_value_ROT_Y)==-135 &&
								tpl(generatedTemplate)->count==2 && SceneryAttachment::Owner(live(generatedItem))==live(generatedOwner),
								"whole scenery duplicate did not remap actual generated ownership");
							if (copiedSceneId.isEmpty())
							{
								copiedSceneId=sid(copyScene);
								copiedFrameId=sid(copyFrame);
								copiedItemId=sid(copyItem);
							}
							else
								check(copiedSceneId==sid(copyScene) && copiedFrameId==sid(copyFrame) && copiedItemId==sid(copyItem),
									"whole scenery duplicate redo changed save ids");
						};
						tl_deselect_all();
						tl_select(ScopeAny(scene()->id));
						global::list_item_value=null_;
						action_tl_duplicate(scope);
						check(global::_app->history_amount==activeHistory+1,"whole scenery duplicate history differs");
						verifyCopy();
						action_toolbar_undo(scope);
						check(!live(copiedSceneId) && !live(copiedFrameId) && !live(copiedItemId) &&
							Object::GetAll(ID_obj_timeline).size()==oldIds.size() && tpl(generatedTemplate)->count==1,
							"whole scenery duplicate undo leaked generated ownership");
						action_toolbar_redo(scope);
						verifyCopy();
						action_toolbar_undo(scope);
						check(!live(copiedSceneId) && !live(copiedFrameId) && !live(copiedItemId) &&
							SceneryAttachment::Owner(live(generatedItem))==painting(),"whole scenery duplicate replay changed the original");
						std::fprintf(stderr,"native filled frame %s whole scenery duplicate remaps generated ownership and exact undo redo IDs\n",label);
					}
					makeApple("authored attached apple",part->id,attachedTemplate,attachedItem);
					check(live(attachedItem)->generated_attachment_owner.isEmpty() && !SceneryAttachment::Owner(live(attachedItem)),
						"ordinary authored attachment acquired provenance");
					const auto before=Object::GetAll(ID_obj_timeline);
					const IntType duplicateHistory=global::_app->history_amount-global::_app->history_pos;
					const auto duplicate=[&]() -> obj_timeline* {
						obj_timeline* found=nullptr;
						for (IntType id:Object::GetAll(ID_obj_timeline))
							if (!before.contains(id))
								if (auto* other=ObjTypeOpt(obj_timeline,id);other && other->type==e_tl_type_ITEM)
								{
									check(!found,"native duplicate produced multiple items");
									found=other;
								}
						return found;
					};
					auto checkDuplicate=[&] {
						auto* copy=duplicate();
						check(copy && copy->temp==tpl(generatedTemplate)->id && copy->parent==part->id &&
							copy->generated_attachment_owner.isEmpty() && !SceneryAttachment::Owner(copy) &&
							live(generatedItem)->generated_attachment_owner==generatedOwner && tpl(generatedTemplate)->count==2,
							"ordinary duplicate copied generated ownership");
					};
					tl_deselect_all();
					tl_select(ScopeAny(item->id));
					global::list_item_value=null_;
					action_tl_duplicate(scope);
					check(global::_app->history_amount==duplicateHistory+1,"native duplicate history differs");
					checkDuplicate();
					action_toolbar_undo(scope);
					check(!duplicate() && tpl(generatedTemplate)->count==1,"native duplicate undo differs");
					action_toolbar_redo(scope);
					checkDuplicate();
					action_toolbar_undo(scope);
					check(!duplicate() && SceneryAttachment::Owner(live(generatedItem))==painting(),"native original ownership changed by duplicate history");
					checkUiSelection(live(generatedItem));
					std::fprintf(stderr,"native generated ownership %s serialized/reopened exact and ordinary duplicate undo redo clears provenance\n",label);
				}
				check(sceneryResource()->scenery_tl_all_types>0,"native source extraction control not enabled");
				historyBefore=global::_app->history_amount-global::_app->history_pos;
				filter(false);
				phase=4;
			}
			else if (phase==4)
			{
				update();
				check(!painting() && global::_app->history_amount==historyBefore+1,"native filter did not remove painting");
				if (generatedMode)
				{
					check(!live(generatedItem) && tpl(generatedTemplate) && tpl(generatedTemplate)->count==0,
						"native generated attachment was detached or deleted its reusable template");
					checkUiSelection(nullptr);
					verifyApple(attachedTemplate,attachedItem,scene()->id);
					check(!SceneryAttachment::Owner(live(attachedItem)),"authored attachment became generated");
					std::fprintf(stderr,"native generated ownership %s filter removes generated child and preserves authored child\n",label);
				}
				else
				{
					verifyApple(generatedTemplate,generatedItem,scene()->id);
					std::fprintf(stderr,"native ownership %s filter preserves ordinary child at scenery root (not attachment ownership)\n",label);
				}
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				action_toolbar_undo(scope);
				phase=5;
			}
			else if (phase==5)
			{
				update();
				check(global::_app->history_pos==1 && sid(modelPart())==generatedParent,"native filter undo did not restore original part");
				verifyApple(generatedTemplate,generatedItem,modelPart()->id);
				if (generatedMode)
				{
					check(live(generatedItem)->generated_attachment_owner==generatedOwner && SceneryAttachment::Owner(live(generatedItem))==painting(),
						"native filter undo lost generated ownership or identity");
					verifyApple(attachedTemplate,attachedItem,modelPart()->id);
					checkUiSelection(live(generatedItem));
					std::fprintf(stderr,"native generated ownership %s redo precondition selected generated item and open transform panel\n",label);
				}
				action_toolbar_redo(scope);
				phase=6;
			}
			else if (phase==6)
			{
				if (generatedMode)
				{
					checkUiSelection(nullptr);
					std::fprintf(stderr,"native generated ownership %s actual post-redo draw has cleared selection and closed transform panel\n",label);
				}
				update();
				check(!painting() && global::_app->history_pos==0,"native filter redo differs");
				if (generatedMode)
				{
					check(!live(generatedItem) && tpl(generatedTemplate) && tpl(generatedTemplate)->count==0,
						"native generated filter redo differs");
					verifyApple(attachedTemplate,attachedItem,scene()->id);
					std::fprintf(stderr,"native generated ownership %s filter undo restores exact provenance and redo removes generated child only\n",label);
				}
				else
					verifyApple(generatedTemplate,generatedItem,scene()->id);
				filter(true);
				phase=7;
			}
			else if (phase==7)
			{
				update();
				check(modelPart() && global::_app->history_pos==0,"native re-extract failed");
				if (generatedMode)
				{
					auto* regenerated=findGenerated();
					check(!live(generatedItem) && tpl(generatedTemplate) && tpl(generatedTemplate)->count==1 && regenerated->temp==tpl(generatedTemplate)->id,
						"actual re-extract did not reuse generated template");
					generatedItem=sid(regenerated);
					generatedOwner=sid(painting());
					generatedParent=sid(modelPart());
					verifyApple(attachedTemplate,attachedItem,scene()->id);
				}
				else
					verifyApple(generatedTemplate,generatedItem,scene()->id);
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				check(project_save(scope) && project_load(scope,StringType(file),true),"native detached child save/reopen failed");
				phase=8;
			}
			else if (phase==8)
			{
				update();
				check(modelPart() && bytes(source)==sourceBytes,"native re-extracted source changed");
				if (generatedMode)
				{
					check(sid(findGenerated())==generatedItem && sid(painting())==generatedOwner && sid(modelPart())==generatedParent,
						"native re-extracted identity changed on reopen");
					verifyApple(attachedTemplate,attachedItem,scene()->id);
					check(live(attachedItem)->generated_attachment_owner.isEmpty(),"authored provenance appeared after reopen");
					std::fprintf(stderr,"native filled frame %s re-extracted actual apple and authored child preserved after reopen\n",label);
				}
				else
				{
					verifyApple(generatedTemplate,generatedItem,scene()->id);
					std::fprintf(stderr,"native ownership %s filter undo redo re-extract and save/reopen preserves ordinary detached child\n",label);
				}
				verifyApple(authoredTemplate,authoredItem,global::_app->id);
				originalSceneId=sid(scene());
				rigPath=QDir(QFileInfo(file).absolutePath()).filePath("generated-frame.miobject");
				check(!QFileInfo::exists(rigPath),"owned rig output unexpectedly exists");
				global::save_folder=filename_dir(StringType(rigPath));
				global::load_folder=global::_app->project_folder;
				project_save_start(StringType(rigPath),false);
				tl_save(ScopeAny(scene()->id));
				project_save_objects(scope);
				project_save_done();
				rigBytes=bytes(rigPath);
				const auto rig=QJsonDocument::fromJson(rigBytes).object();
				int owners=0,links=0;
				for (const auto& entry:rig["timelines"].toArray())
				{
					const auto row=entry.toObject();
					if (row["id"].toString()==generatedItem && row["generated_attachment_owner"].toString()==generatedOwner)
						++owners;
				}
				for (const auto& entry:rig["templates"].toArray())
					if (entry.toObject()["generated_apple_template"].toString()==generatedTemplate)
						++links;
				check(owners==1 && links==1,"native selected-object export omitted generated provenance or linked template");
				rigBeforeHistory=global::_app->history_amount-global::_app->history_pos;
				rigBeforeTimelines=Object::GetAll(ID_obj_timeline).size();
				rigBeforeTemplates=Object::GetAll(ID_obj_template).size();
				check(asset_load(scope,StringType(rigPath)) && global::_app->history_amount==rigBeforeHistory+1,
					"native selected-object import failed");
				phase=9;
			}
			else if (phase==9 || phase==10)
			{
				update();
				obj_timeline *copyScene=nullptr,*copyFrame=nullptr,*copyItem=nullptr;
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SCENERY && sid(t)!=originalSceneId)
					{
						check(!copyScene,"more than one imported duplicate scenery");
						copyScene=t;
					}
				check(copyScene && live(originalSceneId),"native selected-object scenery roots missing");
				auto* owner=ObjTypeOpt(obj_template,copyScene->temp.ToInt());
				auto* copyTemplate=SceneryAttachment::LinkedItem(owner,"apple");
				check(owner && copyTemplate && sid(copyTemplate)!=generatedTemplate && copyTemplate->item_slot==slot &&
					copyTemplate->item_vbuffer!=null_ && copyTemplate->count==1,"native loaded template ID did not remap");
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_SPECIAL_BLOCK &&
						t->model_name==StringType("item_frame") && t->part_of==copyScene->id)
					{
						check(!copyFrame,"more than one remapped frame");
						copyFrame=t;
					}
				check(copyFrame && sid(copyFrame)!=generatedOwner,"native loaded frame ID did not remap");
				for (IntType id:Object::GetAll(ID_obj_timeline))
					if (auto* t=ObjTypeOpt(obj_timeline,id);t && t->type==e_tl_type_ITEM && SceneryAttachment::Owner(t)==copyFrame)
					{
						check(!copyItem,"more than one remapped generated apple");
						copyItem=t;
					}
				check(copyItem && sid(copyItem)!=generatedItem && copyItem->temp==copyTemplate->id &&
					copyItem->generated_attachment_owner==sid(copyFrame) && copyItem->value_default.Value(e_value_ROT_Y)==-135 &&
					SceneryAttachment::Owner(live(generatedItem))==live(generatedOwner) && tpl(generatedTemplate)->count==1,
					"native remapped apple points to original or loses provenance");
				if (phase==9)
				{
					remappedSceneId=sid(copyScene); remappedFrameId=sid(copyFrame);
					remappedItemId=sid(copyItem); remappedTemplateId=sid(copyTemplate);
				}
				else
					check(remappedSceneId==sid(copyScene) && remappedFrameId==sid(copyFrame) &&
						remappedItemId==sid(copyItem) && remappedTemplateId==sid(copyTemplate),
						"native selected-object redo changed remapped IDs");
				action_toolbar_undo(scope);
				check(!live(remappedSceneId) && !live(remappedFrameId) && !live(remappedItemId) && !tpl(remappedTemplateId) &&
					Object::GetAll(ID_obj_timeline).size()==rigBeforeTimelines &&
					Object::GetAll(ID_obj_template).size()==rigBeforeTemplates &&
					bytes(rigPath)==rigBytes && bytes(source)==sourceBytes &&
					SceneryAttachment::Owner(live(generatedItem))==live(generatedOwner),"native selected-object undo changed original or leaked copied objects");
				if (phase==9)
				{
					action_toolbar_redo(scope);
					phase=10;
				}
				else
				{
					std::fprintf(stderr,"native filled frame %s selected-object collision remaps both save IDs and preserves original through undo redo\n",label);
					if (layout==0)
					{
						layout=1;
						phase=0;
					}
					else
					{
						if (generatedMode)
							std::fprintf(stderr,"native filled frame actual import redo, filter, re-extract and reopen passed\n");
						else
							std::fprintf(stderr,"native scenery item ownership boundaries proven; explicit replay and generated-child ownership required\n");
						project_reset(scope);
						phase=-1;
						qApp->exit(0);
					}
				}
			}
			std::fflush(stderr);
		}
		catch (const QString& error)
		{
			std::fprintf(stderr,"native scenery ownership phase %d layout %d failed: %s\n",phase,layout,qPrintable(error));
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		catch (const std::exception& error)
		{
			std::fprintf(stderr,"native scenery ownership phase %d layout %d failed: %s\n",phase,layout,error.what());
			std::fflush(stderr);
			phase=-1;
			qApp->exit(1);
		}
		return true;
	}

	void RunWorldLifecycleTest()
	{
		if(RunNativePreviewMeshBenchmark())return;
		if (RunNativePlainFrameTest())
			return;
		if (RunNativeFilledFrameTest())
			return;
		if (RunNativeOrdinaryIdReferenceTest())
			return;
		if (RunNativeOrdinaryReopenIdsTest())
			return;
		if (RunNativeScenerySelectionLifecycleTest())
			return;
		RunNativeTrimPaletteProbe();
		RunNativeLegacySkinMapProbe();
		RunNativeAuthoredPotExportProbe();
		if (RunNativeSmokeBakeDirtyTest())
			return;
		if (RunNativeSmokeBakePathTest())
			return;
		if (RunNativeSmokeDirtyTest())
			return;
		if (RunNativeSmokeShapePersistenceTest())
			return;
		if (RunNativeBlockSheetColormapReloadTest())
			return;
		if (RunNativeFontReloadCacheTest())
			return;
		if (RunNativeFontReloadFallbackTest())
			return;
		if (RunNativeLegacyPngToastTest())
			return;
		if (RunNativeLegacyPngCollisionTest())
			return;
		if (RunNativeMovieHiddenAudioTest())
			return;
		if (RunNativeAudioPreviewPhaseTest())
			return;
		if (RunNativeReactiveResourceHistoryTest())
			return;
		if (RunNativeImageSequenceUiTest())
			return;
		if (RunNativeLegacyPackSaveAsTest())
			return;
		if (RunNativeGradeFileUiTest())
			return;
		if (RunNativeProjectBackupOwnershipTest() || RunNativeShaderGraphUiTest() || RunNativeCameraLensUiTest() || RunNativeMaterialMapInspectorTest())
			return;
		if (RunNativeChannelDragAxisTest() || RunNativePoseClampFeedbackTest() || RunNativeLayerFitEndUiTest() || RunNativeLayerMoveToPlayheadUiTest() || RunNativePosePlayheadUiTest() || RunNativeAnimationClipRangeUiTest() || RunNativeKeyframeMoveTest() || RunNativeKeyframePasteTest() || RunNativeResetTemplateTest() || RunNativeViewportExportStateTest() || RunNativeMotionBlurStillTest() || RunNativeRenderQueueDialogTest())
			return;
		if (RunNativeMatrixOrderTest())
			return;
		if (RunNativeMinecraftMapTest())
			return;
		if (RunNativeFlatModelCreationTest())
			return;
		if (RunNativeSchematicPaletteIndexTest())
			return;
		if (RunNativeSceneryPartRootTest())
			return;
		if (RunNativeSceneryRebindTest())
			return;
		if (RunNativeLitematicEntityOriginTest())
			return;
		if (RunNativeDimensionRegionFormatsTest())
			return;
		if (RunNativeDimensionPreviewIdentityTest())
			return;
		if (RunNativeGrassAliasTest())
			return;
		if (RunNativePathFilterTest())
			return;
		if (RunNativeWaterFilterTest())
			return;
		if (RunNativeFilterVersionTest())
			return;
		if (RunNativeCacheSourceTest())
			return;
		if (RunNativeCustomDepthSortTest())
			return;
		if (RunNativePathFollowerFanoutTest())
			return;
		if (RunNativeModelTreeReloadTest())
			return;
		if (RunNativeModelRebindTest())
			return;
		CheckPreviewAtlasCache();
		static const QString root = qEnvironmentVariable("MINEIMATOR_WORLD_LIFECYCLE_FIXTURE");
		static QElapsedTimer deadline;
		static int phase = 0;
		static IntType resourceCount = 0;
		if (root.isEmpty() || phase < 0 || phase >= 22)
			return;
		auto fail = [&](const QString& message)
		{
			std::fprintf(stderr, "world lifecycle phase %d failed: %s\n", phase, qPrintable(message));
			std::fflush(stderr);
			phase = -1;
			qApp->exit(1);
		};
		auto advance = [&](const char* message)
		{
			std::fprintf(stderr, "world lifecycle phase %d: %s\n", phase, message);
			std::fflush(stderr);
			phase++;
		};
		if (!deadline.isValid())
			deadline.start();
		if (deadline.elapsed() > 90000)
		{
			if (global::_app && Region::loader)
				std::fprintf(stderr, "state=%s active=%d pending=%d regions=%d path=%s\n",
					qPrintable(global::_app->window_state.QStr()), int(Region::loader->IsActive()),
					int(Region::loader->HasPause()), int(World::regions.size()),
					qPrintable(World::currentRegionsDir.absolutePath()));
			fail("timeout");
			return;
		}
		if (!global::_app || !Region::loader || load_active())
			return;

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

		try
		{
			switch (phase)
			{
				case 0:
				{
					if (global::_app->window_state != "")
						return;
					CheckPreviewVertexReuse();
					CheckUniformPreviewFaces();
					CheckPlayerOrder(root);
					popup_close(scope);
					project_reset(scope);
					const QString folder = QDir(root).filePath("project");
					QDir().mkpath(folder);
					global::_app->project_name = StringType("world-lifecycle");
					global::_app->project_folder = StringType(folder);
					global::_app->project_file = StringType(QDir(folder).filePath("world-lifecycle.miproject"));
					begin("");
					advance("requested default legacy overworld");
					break;
				}

				case 1:
					if (ready("region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(8, 64, 8)))
							{ fail("legacy default spawn changed"); return; }
						Region* region = World::regions.first();
						Section* stone = region->loadedSections[(64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ];
						if (!stone || stone->preview.blockStyleIndices.Size() || stone->preview.states.Size() != SECTION_SIZE3)
							{ fail("uniform stone preview lost varying light"); return; }
						const PreviewState stoneFirst = stone->GetPreviewState({0, 0, 0}, Region::FIRST);
						const PreviewState stoneSecond = stone->GetPreviewState({2, 0, 0}, Region::FIRST);
						const PreviewState airFirst = stone->GetPreviewState({16, 0, 0}, Region::FIRST);
						const PreviewState airSecond = stone->GetPreviewState({18, 0, 0}, Region::FIRST);
						if (!stoneFirst.IsBlock() || !stoneSecond.IsBlock() || stoneFirst.GetLight() != 3 || stoneSecond.GetLight() != 4 ||
							airFirst.IsBlock() || airSecond.IsBlock() || airFirst.GetLight() != 3 || airSecond.GetLight() != 4)
							{ fail("uniform material preview lookup lost local or neighboring light"); return; }
						std::fprintf(stderr, "uniform stone and neighboring air light verified\n");
						const IntType base = (64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ;
						for (IntType slot : {2, 4})
						{
							Section* lava = region->loadedSections[base + slot];
							Section* mixed = region->loadedSections[base + slot + 1];
							if (!lava || !mixed || lava->preview.blockStyleIndices.Size() || mixed->preview.blockStyleIndices.Size() != SECTION_SIZE3)
								{ fail("lava fixture preview sections missing or wrong palette"); return; }
							const PreviewState lavaState = lava->GetPreviewState({0, 0, 0}, Region::FIRST);
							const PreviewState mixedState = mixed->GetPreviewState({0, 0, 0}, Region::FIRST);
							const PreviewState mixedStone = mixed->GetPreviewState({15, 15, 15}, Region::FIRST);
							if (!lavaState.IsBlock() || lavaState.GetLight() != 15 || mixedState.value != lavaState.value ||
								!mixedStone.IsBlock() || mixedStone.GetLight() != 0)
								{ fail("lava preview emission differs between uniform and packed palettes"); return; }
						}
						std::fprintf(stderr, "uniform and packed lava preview emission verified\n");
						for (IntType slot : {6, 7})
						{
							Section* cave = region->loadedSections[base + slot];
							if (!cave || cave->preview.hasBlocks != false || !cave->preview.states.Size() ||
								cave->preview.blockStyleIndices.Size() != (slot == 7 ? SECTION_SIZE3 : 0))
								{ fail("cave air preview geometry flag or palette mismatch"); return; }
							const auto first = cave->GetPreviewState({0, 0, 0}, Region::FIRST);
							const auto second = cave->GetPreviewState({2, 0, 0}, Region::FIRST);
							const auto last = cave->GetPreviewState({15, 15, 15}, Region::FIRST);
							if (first.IsBlock() || first.IsWaterlogged() || second.IsBlock() || second.IsWaterlogged() ||
								last.IsBlock() || last.IsWaterlogged() || first.GetLight() != 3 || second.GetLight() != 4 || last.GetLight() != 13)
								{ fail("cave air state or neighboring light changed"); return; }
							Chunk* chunk = region->chunks[slot];
							for (const auto& mesh : chunk->meshes)
								if (mesh.faceDirections[64 / SECTION_SIZE - CHUNK_SECTION_MIN])
									{ fail("nonrendering cave air produced mesh faces"); return; }
						}
						std::fprintf(stderr, "native cave air skips empty section mesh and retains exact light\n");

						select();
						World::preview->exportFilename = output;
						World::preview->exportBox = World::preview->selection;
						Region::loader->Pause(RegionLoader::PauseAction::Export);
						advance("overworld preview ready; export requested");
					}
					break;

				case 2:
					if (ready("region") && World::preview->exportFilename.isEmpty())
					{
						if (!QFileInfo(output).isFile() || QFileInfo(output).size() == 0)
							{ fail("selection not exported"); return; }
						world_import_select_world(scope, StringType(root), StringType("the_nether"), false);
						world_import_select_world(scope, StringType(root), StringType("overworld"), false);
						world_import_cancel();
						advance("export verified; superseded dimension selection and cancel requested");
					}
					break;

				case 3:
					if (closed())
					{
						begin("the_nether");
						advance("cancel completed; requested nether");
					}
					break;

				case 4:
					if (ready("DIM-1/region"))
					{
						Section* uniform = World::regions.first()->loadedSections[(64 / SECTION_SIZE - CHUNK_SECTION_MIN) * REGION_SECTIONS_XZ];
						if (!uniform || uniform->preview.blockStyleIndices.Size() || uniform->preview.states.Size() ||
							uniform->GetPreviewState({0, 0, 0}, Region::FIRST).GetLight() != 15)
							{ fail("uniform light preview did not retain the compact path"); return; }
						select();
						resourceCount = Object::GetAll(ID_obj_resource).size();
						world_import_confirm();
						advance("nether preview ready; confirm requested");
					}
					break;

				case 5:
					if (closed())
					{
						if (Object::GetAll(ID_obj_resource).size() <= resourceCount)
							{ fail("import resource not created"); return; }
						obj_resource* imported = nullptr;
						for (IntType id : Object::GetAll(ID_obj_resource))
						{
							obj_resource* resource = ObjTypeOpt(obj_resource, id);
							if (resource && resource->type.ToInt() == e_res_type_FROM_WORLD &&
								resource->world_regions_dir.QStr() == QDir(root).filePath("DIM-1/region"))
							{
								imported = resource;
								break;
							}
						}
						if (!imported)
							{ fail("nether world resource not found"); return; }
						const QString folder = StringType(global::_app->project_folder).QStr();
						const QString snapshot = QDir(folder).filePath(imported->filename.ToStr().QStr());
						const QFileInfo info(snapshot);
						static QString previousStatus;
						const QString status = QString("ready=%1 history_loaded=%2 file=%3 bytes=%4 stage=%5")
							.arg(int(imported->ready)).arg(int(imported->loaded))
							.arg(info.absoluteFilePath()).arg(info.size())
							.arg(imported->load_stage.QStr());
						if (status != previousStatus)
						{
							std::fprintf(stderr, "world lifecycle import: %s\n", qPrintable(status));
							std::fflush(stderr);
							previousStatus = status;
						}
						if (!info.absoluteFilePath().startsWith(QDir(root).absolutePath() + "/"))
							{ fail("snapshot path is outside the disposable fixture"); return; }
						if (!imported->ready || !info.isFile() || info.size() == 0)
							return;
						QByteArray snapshotData;
						if (!Gzip::Decompress(snapshot, snapshotData))
							{ fail("could not decode committed world snapshot"); return; }
						if (!snapshotData.contains("minecraft:netherrack"))
							{ fail("nether world snapshot missing selected block"); return; }
						begin("overworld");
						advance("import confirmed; reopened overworld");
					}
					break;

				case 6:
					if (Region::loader->IsActive() && World::currentRegionsDir.absolutePath() == QDir(root).filePath("region"))
					{
						world_import_cancel();
						advance("legacy lifecycle verified; close before 1.21.9 spawn check");
					}
					break;

				case 7:
					if (closed())
					{
						world_import_begin(scope, true, null_);
						world_import_select_world(scope, StringType(QDir(root).filePath("spawn-nether")), StringType(""), false);
						if (global::_app->world_import_dimension != "the_nether")
							{ fail("1.21.9 no-player world did not select its Nether spawn dimension"); return; }
						advance("requested default Nether spawn dimension");
					}
					break;

				case 8:
					if (ready("spawn-nether/DIM-1/region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(8, 81, 9)))
							{ fail("Nether spawn preview did not use actual spawn origin"); return; }
						world_import_select_world(scope, StringType(QDir(root).filePath("spawn-nether")), StringType("overworld"), false);
						advance("Nether spawn preview verified; explicit overworld requested");
					}
					break;

				case 9:
					if (ready("spawn-nether/region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(0, 80, 0)))
							{ fail("explicit overworld incorrectly reused Nether spawn"); return; }
						world_import_select_world(scope, StringType(QDir(root).filePath("spawn-player")), StringType(""), false);
						if (global::_app->world_import_dimension != "overworld")
							{ fail("player dimension did not retain precedence over Nether spawn"); return; }
						advance("explicit overworld fallback verified; player world requested");
					}
					break;

				case 10:
					if (ready("spawn-player/region"))
					{
						if (!World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(6, 82, 7)))
							{ fail("embedded player preview did not retain camera origin"); return; }
						world_import_select_world(scope, StringType(QDir(root).filePath("spawn-player")), StringType("the_nether"), false);
						advance("player precedence verified; explicit spawn dimension requested");
					}
					break;

				case 11:
					if (ready("spawn-player/DIM-1/region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(8, 81, 9)))
							{ fail("explicit Nether preview with overworld player did not use Nether spawn"); return; }
						world_import_select_world(scope, StringType(QDir(root).filePath("spawn-unknown")), StringType(""), false);
						if (global::_app->world_import_dimension != "overworld")
							{ fail("unavailable spawn dimension did not fall back to overworld"); return; }
						advance("explicit Nether spawn origin verified; unsupported spawn fallback requested");
					}
					break;

				case 12:
					if (ready("spawn-unknown/region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(0, 80, 0)))
							{ fail("unavailable spawn dimension incorrectly reused coordinates"); return; }
						std::fprintf(stderr, "1.21.9 spawn dimension, player precedence, explicit selection and unavailable fallback verified\n");
						world_import_select_world(scope, StringType(QDir(root).filePath("modern-multiplayer")), StringType(""), false);
						if (global::_app->world_import_dimension != "overworld")
							{ fail("modern world without local reference did not choose newest guest"); return; }
						advance("modern world without local reference requested");
					}
					break;

				case 13:
					if (ready("modern-multiplayer/dimensions/minecraft/overworld/region"))
					{
						SaveInfo info;
						if (!World::ReadSave(QDir(root).filePath("modern-multiplayer"), info) || !info.hasPlayer ||
							info.playerDim != "overworld" || info.playerPos.x != 11 || info.playerPos.y != 71.5 ||
							info.playerPos.z != 5 || info.playerRot.x != 10 || info.playerRot.y != 150 ||
							!World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(11, 71, 5)))
							{ fail("modern multiplayer newest control changed"); return; }
						if (!World::ReadSave(QDir(root).filePath("modern-singleplayer"), info, false) || info.hasPlayer ||
							info.spawnDim != "overworld" || info.spawnPos.x != 8 || info.spawnPos.y != 81 || info.spawnPos.z != 9)
							{ fail("modern world read without player changed"); return; }
						std::fprintf(stderr, "native modern multiplayer newest and metadata-only controls passed\n");
						world_import_select_world(scope, StringType(QDir(root).filePath("modern-singleplayer")), StringType(""), false);
						advance("requested referenced singleplayer world");
					}
					break;

				case 14:
					if (ready("modern-singleplayer/dimensions/minecraft/the_nether/region") ||
						ready("modern-singleplayer/dimensions/minecraft/overworld/region"))
					{
						SaveInfo info;
						if (!World::ReadSave(QDir(root).filePath("modern-singleplayer"), info))
							{ fail("modern referenced world unreadable"); return; }
						const auto& origin = World::preview->worldOriginPos;
						std::fprintf(stderr, "native modern singleplayer reference metadata dimension=%s pos=%.2f,%.2f,%.2f rotation=%.2f,%.2f selected=%s preview=%d origin=%lld,%lld,%lld path=%s\n",
							qPrintable(info.playerDim), double(info.playerPos.x), double(info.playerPos.y), double(info.playerPos.z),
							double(info.playerRot.x), double(info.playerRot.y), qPrintable(global::_app->world_import_dimension.Str().QStr()),
							int(World::preview->hasPlayer), static_cast<long long>(origin.x), static_cast<long long>(origin.y), static_cast<long long>(origin.z),
							qPrintable(World::currentRegionsDir.absolutePath()));
						std::fflush(stderr);
						if (!info.hasPlayer || info.playerDim != "the_nether" || info.playerPos.x != 6 ||
							info.playerPos.y != 66.5 || info.playerPos.z != 7 || info.playerRot.x != -5 ||
							info.playerRot.y != 90 || global::_app->world_import_dimension != "the_nether" ||
							!ready("modern-singleplayer/dimensions/minecraft/the_nether/region") ||
							!World::preview->hasPlayer || !(origin == WorldVec(6, 66, 7)))
							{ fail("modern singleplayer UUID did not select referenced host metadata and preview"); return; }
						world_import_select_world(scope, StringType(QDir(root).filePath("modern-singleplayer")), StringType("overworld"), false);
						advance("referenced host verified; requested explicit spawn dimension");
					}
					break;

				case 15:
					if (ready("modern-singleplayer/dimensions/minecraft/overworld/region"))
					{
						if (World::preview->hasPlayer || !(World::preview->worldOriginPos == WorldVec(8, 81, 9)))
							{ fail("modern explicit overworld reused Nether player origin"); return; }
						std::fprintf(stderr, "native modern singleplayer UUID selects referenced host and preserves explicit spawn preview\n");
						SaveInfo info;
						if (!World::ReadSave(QDir(root).filePath("modern-duplicate-valid"), info) ||
							!info.hasPlayer || info.playerDim != "the_nether" || info.playerPos.x != 6 ||
							info.playerPos.y != 66.5 || info.playerPos.z != 7)
							{ fail("last valid local reference did not win"); return; }
						if (!World::ReadSave(QDir(root).filePath("modern-duplicate-data"), info) ||
							!info.hasPlayer || info.playerDim != "overworld" || info.playerPos.x != 11 ||
							info.playerPos.y != 71.5 || info.playerPos.z != 5)
							{ fail("last Data compound did not control local reference"); return; }
						std::fprintf(stderr, "native modern duplicate Data and reference semantics passed\n");
						world_import_select_world(scope, StringType(QDir(root).filePath("modern-missing")), StringType(""), false);
						advance("requested missing referenced host");
					}
					break;

				case 16:
				case 17:
				case 18:
				case 19:
				case 20:
				case 21:
				{
					static const char* bad[] = {"modern-missing", "modern-corrupt", "modern-invalid-player",
						"modern-malformed-length", "modern-wrong-type", "modern-duplicate-invalid"};
					const QString name = QString::fromLatin1(bad[phase - 16]);
					if (ready(name + "/dimensions/minecraft/overworld/region"))
					{
						SaveInfo info;
						if (!World::ReadSave(QDir(root).filePath(name), info) || info.hasPlayer ||
							info.spawnDim != "overworld" || info.spawnPos.x != 8 || info.spawnPos.y != 81 ||
							info.spawnPos.z != 9 || World::preview->hasPlayer ||
							global::_app->world_import_dimension != "overworld" ||
							!(World::preview->worldOriginPos == WorldVec(8, 81, 9)))
							{ fail("invalid local reference did not preserve spawn-only preview: " + name); return; }
						const SaveInfo spawnOnly = info;
						if (!World::ReadSave(QDir(root).filePath(name), info, false) || info.hasPlayer ||
							info.playerDim != spawnOnly.playerDim || !(info.playerPos == spawnOnly.playerPos) ||
							!(info.playerRot == spawnOnly.playerRot))
							{ fail("metadata-only read changed for invalid local reference: " + name); return; }
						std::fprintf(stderr, "native modern invalid local reference spawn verified %s\n", qPrintable(name));
						if (phase < 21)
						{
							world_import_select_world(scope, StringType(QDir(root).filePath(bad[phase - 15])), StringType(""), false);
							advance("requested next invalid local reference");
						}
						else
						{
							std::fprintf(stderr, "native modern invalid player references use spawn without guest fallback\n");
							std::fprintf(stderr, "world lifecycle checks passed\n");
							std::fflush(stderr);
							advance("exit with active world loader");
							qApp->exit(0);
						}
					}
					break;
				}
			}
		}
		catch (const QString& error)
		{
			fail(error);
		}
		catch (const std::exception& error)
		{
			fail(QString::fromUtf8(error.what()));
		}
	}
}
