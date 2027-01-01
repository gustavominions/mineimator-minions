#include "Generated/GmlFunc.hpp"
#include "Generated/Scripts.hpp"

#include "AppHandler.hpp"
#include "Asset/DataStructure.hpp"
#include "Asset/Object.hpp"
#include "Asset/Sprite.hpp"
#include "Render/TexturePage.hpp"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QMutex>
#include <QQueue>
#include <QSaveFile>
#include <QWaitCondition>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <algorithm>
#include <cstdio>
#include <QtGui/private/qpnghandler_p.h>

namespace CppProject
{
	static constexpr uchar PACK_CACHE_FORMAT = 6;
	static constexpr qint64 PACK_CACHE_MAX_IMAGE_BYTES = 512LL * 1024 * 1024;

	IntType BlockJsonHash(const Map* hashes);
	IntType JsonStringHash(const QByteArray& bytes);

	struct PackCacheWrite
	{
		struct Image
		{
			int offset;
			IntType channel;
			QImage pixels;
			int aliasOf = -1;
			int aliasUses = 0;
		};

		QString filename;
		QByteArray data;
		QVector<Image> images;

		bool useAliases = true;
		QString stageRoot, stageLabel;
		qint64 stageEncodes=0,stageAliases=0,stageFallbacks=0,stageEncodeNs=0;
		BoolType Write();
	};

	class PackCacheWriter : public QThread
	{
	public:
		void Enqueue(PackCacheWrite write);
		void Finish();

	private:
		void run() override;

		QMutex mutex;
		QWaitCondition ready;
		QQueue<PackCacheWrite> pending;
		bool stopping = false;
	};

	static PackCacheWriter* packCacheWriter = nullptr;

	// Replace any queued snapshot for the same file with the latest one
	void PackCacheWriter::Enqueue(PackCacheWrite write)
	{
		QMutexLocker lock(&mutex);
		for (PackCacheWrite& queued : pending)
		{
			if (queued.filename != write.filename)
				continue;

			queued = std::move(write);
			return;
		}

		pending.enqueue(write);
		ready.wakeOne();
	}

	// Drain queued writes before leaving the worker
	void PackCacheWriter::Finish()
	{
		{
			QMutexLocker lock(&mutex);
			stopping = true;
			ready.wakeOne();
		}

		wait();
	}

	static bool PackAliasExactFile(const QString& a,const QString& b)
	{
		QFile first(a),second(b);
		if(!first.open(QIODevice::ReadOnly)||!second.open(QIODevice::ReadOnly)||first.size()!=second.size())
			return false;
		while(!first.atEnd())
		{
			const auto left=first.read(1024*1024),right=second.read(1024*1024);
			if(left.isEmpty()||left!=right)return false;
		}
		return second.atEnd()&&first.error()==QFile::NoError&&second.error()==QFile::NoError;
	}
	
	static bool PackAliasStage(const PackCacheWrite& snapshot)
	{
		const QDir root(snapshot.stageRoot);
		if(!root.exists())return false;
		const QString prefix=root.filePath(snapshot.stageLabel);
		const QString original=prefix+"-a.packcache",candidate=prefix+"-b.packcache";
		const QString report=prefix+".json";
		qint64 planned=0,plannedBytes=0,encodedInputs=0;
		for(const auto& image:snapshot.images)
		{
			if(!image.pixels.isNull())++encodedInputs;
			if(image.aliasOf>=0){++planned;plannedBytes+=image.pixels.sizeInBytes();}
		}
		const int modes[]={0,1,1,0};
		QJsonArray evidence;
		for(int phase=0;phase<4;++phase)
		{
			QVector<qint64> totals,encodes;
			qint64 encoded=0,reused=0;
			for(int rep=0;rep<3;++rep)
			{
				PackCacheWrite trial=snapshot;
				trial.useAliases=modes[phase]!=0;
				trial.filename=prefix+QString("-phase%1-%2.tmp").arg(phase).arg(rep);
				QElapsedTimer total;total.start();
				if(!trial.Write())return false;
				totals.append(total.nsecsElapsed());encodes.append(trial.stageEncodeNs);
				encoded=trial.stageEncodes;reused=trial.stageAliases;
				if(trial.stageFallbacks!=0||encoded!=(encodedInputs-(modes[phase]?planned:0))||
					reused!=(modes[phase]?planned:0))return false;
				if(phase==0&&rep==0)
				{
					QFile::remove(original);
					if(!QFile::rename(trial.filename,original))return false;
				}
				else
				{
					if(!PackAliasExactFile(original,trial.filename))return false;
					if(phase==1&&rep==0)
					{
						QFile::remove(candidate);
						if(!QFile::rename(trial.filename,candidate))return false;
					}
					else if(!QFile::remove(trial.filename))return false;
				}
			}
			std::sort(totals.begin(),totals.end());std::sort(encodes.begin(),encodes.end());
			std::fprintf(stderr,"PACK_ALIAS_ABBA %s phase=%d candidate=%d inputs=%lld aliases=%lld alias_pixel_bytes=%lld encoded=%lld reused=%lld write_ms=%.6f encode_ms=%.6f\n",
				qPrintable(snapshot.stageLabel),phase,modes[phase],(long long)encodedInputs,(long long)planned,
				(long long)plannedBytes,(long long)encoded,(long long)reused,double(totals[1])/1e6,double(encodes[1])/1e6);
			std::fflush(stderr);
			evidence.append(QJsonObject{{"phase",phase},{"candidate",modes[phase]},{"encoded",double(encoded)},
				{"reused",double(reused)},{"write_ms",double(totals[1])/1e6},{"encode_ms",double(encodes[1])/1e6}});
		}
		if(!PackAliasExactFile(original,candidate)||!PackAliasExactFile(original,snapshot.filename))return false;
		QSaveFile manifest(report);
		const auto json=QJsonDocument(QJsonObject{{"label",snapshot.stageLabel},{"actual",snapshot.filename},
			{"baseline",original},{"candidate",candidate},{"aliases",double(planned)},{"inputs",double(encodedInputs)},
			{"bytes",double(QFileInfo(original).size())},{"phases",evidence}}).toJson(QJsonDocument::Compact);
		if(!manifest.open(QIODevice::WriteOnly)||manifest.write(json)!=json.size()||!manifest.commit())return false;
		std::fprintf(stderr,"PACK_ALIAS_EXACT %s aliases=%lld bytes=%lld\n",qPrintable(snapshot.stageLabel),
			(long long)planned,(long long)QFileInfo(original).size());
		std::fflush(stderr);
		return true;
	}

	// Wait for snapshots and write them one at a time
	void PackCacheWriter::run()
	{
		while (true)
		{
			PackCacheWrite write;
			{
				QMutexLocker lock(&mutex);
				while (pending.isEmpty() && !stopping)
					ready.wait(&mutex);

				if (pending.isEmpty())
					return;

				write = pending.dequeue();
			}

			const bool benchmark=!write.stageRoot.isEmpty();
			const PackCacheWrite snapshot=benchmark?write:PackCacheWrite{};
			const bool saved = write.Write();
			if(benchmark&&(!saved||!PackAliasStage(snapshot)))
			{
				std::fprintf(stderr,"PACK_ALIAS_STAGE_FAILURE %s\n",qPrintable(snapshot.stageLabel));
				std::fflush(stderr);
				QFile failure(QDir(snapshot.stageRoot).filePath(snapshot.stageLabel+".failed"));
				if(failure.open(QIODevice::WriteOnly))failure.write("failed\n");
			}
			QMetaObject::invokeMethod(App, [filename = write.filename, saved]
			{
				if (saved)
					DEBUG("Pack cache saved to " + filename);
				else
					WARNING("Could not save pack cache to " + filename);
			}, Qt::QueuedConnection);
		}
	}

	// Join the writer before application teardown
	void PackCacheFinishWrites()
	{
		if (!packCacheWriter)
			return;

		packCacheWriter->Finish();
		deleteAndReset(packCacheWriter);
	}

	class PackCache
	{
	public:
		explicit PackCache(obj_resource* resource);
		~PackCache();

		BoolType Load(QFile& file);
		void Save(const QString& filename);

	private:
		struct Source
		{
			qint64 size = -1;
			qint64 modified = -1;
		};

		struct CachedFrame
		{
			IntType id = null_;
			QByteArray png;
		};

		struct SheetFrame
		{
			IntType channel;
			IntType id = null_;
		};

		BoolType Reject(const QString& reason);
		Source SourceInfo() const;
		QByteArray MidataHash() const;
		QImage SpriteImage(const Sprite* sprite);
		void FreeCpuData();

		BoolType ReadHeader(const QByteArray& midataHash, qint32& packFormat, quint8& hasMaterials, quint8& hasNormals);
		BoolType ReadSprite(IntType& id, CachedFrame* previous = nullptr, QHash<QByteArray, IntType>* shared = nullptr);
		BoolType ReadString(StringType& value);
		BoolType ReadBlockJsons(Map& files, Map& hashes);
		BoolType ReadDepthList(IntType page, List*& list);
		BoolType ReadSpriteMap(Map*& map);
		BoolType ReadUvMap(Map*& map);
		BoolType ReadSheets(IntType count, ArrType& diffuse, ArrType& material, ArrType& normal, BoolType reuseFrames = false);
		BoolType ReadSprites(IntType count, ArrType& images);
		BoolType ReadModelTextures(QVector<ArrType>& modelSprites);
		BoolType ReadCustomSlots(std::unique_ptr<Map>& customSlotMap);

		BoolType WriteHeader(const QByteArray& midataHash);
		BoolType WriteSprite(IntType id, SheetFrame* previous = nullptr);
		BoolType WriteString(const StringType& value);
		BoolType WriteBlockJsons();
		BoolType WriteDepthList(IntType page, IntType id);
		BoolType WriteSpriteMap(IntType id);
		BoolType WriteUvMap(IntType id);
		BoolType WriteSheets(IntType count, const ArrType& diffuse, const ArrType& material, const ArrType& normal, BoolType reuseFrames = false);
		BoolType WriteSprites(IntType count, const ArrType& images);
		BoolType WriteModelTextures();
		BoolType WriteCustomSlots();

		obj_resource* res;
		const List* modelTextures;

		IntType slotStart[e_block_sheet_amount] = {};
		IntType slotEnd[e_block_sheet_amount] = {};
		IntType slotCapacity[e_block_sheet_amount] = {};

		QDataStream stream;
		QVector<Sprite*> sprites;
		QHash<IntType, QImage> pageImages;
		PackCacheWrite write;
	};

	// Bind the cache operation to its resource and model texture list
	PackCache::PackCache(obj_resource* resource)
		: res(resource)
	{
		const obj_minecraft_assets* assets = ObjType(obj_minecraft_assets, global::mc_assets);
		modelTextures = FindList(assets->model_texture_list);

		const List* staticTextures = FindList(assets->block_texture_list.Value(e_block_sheet_STATIC16));
		const List* animatedTextures = FindList(assets->block_texture_ani_list);
		slotStart[e_block_sheet_STATIC16] = staticTextures ? staticTextures->vec.size() : -1;
		slotStart[e_block_sheet_ANIMATED] = animatedTextures ? animatedTextures->vec.size() : -1;

		for (IntType page : { e_block_sheet_STATIC16, e_block_sheet_ANIMATED })
		{
			const VarType size = global::minecraft_block_sheet_size.Value(page);
			slotCapacity[page] = size.Value(X_).ToInt() * size.Value(Y_).ToInt();
		}
	}

	// Release sprites from a failed load
	PackCache::~PackCache()
	{
		for (Sprite* sprite : sprites)
			delete sprite;
	}

	// Log why the cache was rejected
	BoolType PackCache::Reject(const QString& reason)
	{
		DEBUG("Pack cache rejected: " + reason);
		return false;
	}

	// Read the source archive's size and timestamp
	PackCache::Source PackCache::SourceInfo() const
	{
		StringType filename = global::load_assets_zip_file;
		if (res->id != global::mc_res)
			filename = StringType(global::load_folder) + "/" + res->filename.ToStr();

		QFileInfo file(filename.QStr());
		if (res->id != global::mc_res && !file.exists())
			file.setFile(packs_directory_get().QStr() + res->filename.ToStr().QStr());

		if (!file.exists() || !file.isFile())
			return {};

		return { file.size(), file.lastModified().toMSecsSinceEpoch() };
	}

	// Hash the current asset definitions
	QByteArray PackCache::MidataHash() const
	{
		QFile file(global::load_assets_file.QStr());
		if (!file.open(QIODevice::ReadOnly))
			return {};

		return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256);
	}

	// Get the first sprite frame from its texture page or image
	QImage PackCache::SpriteImage(const Sprite* sprite)
	{
		if (!sprite || sprite->frames.isEmpty())
			return {};

		Sprite::Frame* frame = sprite->frames[0];
		if (frame->pageLoc)
		{
			if (!frame->pageLoc->page)
				return {};

			QImage& image = pageImages[sprite->id];
			if (image.isNull())
				image = frame->pageLoc->page->image.copy(frame->pageLoc->rect);

			return image;
		}

		return frame->image;
	}

	// Keep standalone block sheets on the GPU once their cached pixels are available
	void PackCache::FreeCpuData()
	{
		const ArrType* channels[] = {
			&res->block_sheet_texture,
			&res->block_sheet_texture_material,
			&res->block_sheet_texture_normal
		};

		for (const ArrType* sheets : channels)
		{
			for (IntType sheet = 0; sheet < sheets->Size(); sheet++)
			{
				const VarType entry = sheets->Value(sheet);
				const bool animated = (sheet == e_block_sheet_ANIMATED);
				if (animated && !entry.IsArray())
					continue;

				const IntType count = animated ? entry.Arr().Size() : 1;
				for (IntType frame = 0; frame < count; frame++)
				{
					Sprite* sprite = FindSprite(animated ? entry.Arr().Value(frame).ToInt() : entry.ToInt());
					if (!sprite || sprite->frames.isEmpty() ||
						(sprite->size.width() < TexturePage::pageSize && sprite->size.height() < TexturePage::pageSize))
						continue;

					sprite->frames[0]->freeCpuData = true;
				}
			}
		}
	}

	// Validate the cache identity and read the resource pack flags
	BoolType PackCache::ReadHeader(const QByteArray& midataHash, qint32& packFormat, quint8& hasMaterials, quint8& hasNormals)
	{
		uchar format = 0;
		quint16 assetsVersionSize = 0;
		quint8 hashSize = 0;
		qint64 sourceSize = -1;
		qint64 sourceModified = -1;
		stream >> format;
		stream >> assetsVersionSize;
		if (stream.status() != QDataStream::Ok || format != PACK_CACHE_FORMAT || !assetsVersionSize || assetsVersionSize > 64)
			return Reject("header");

		QByteArray assetsVersion(assetsVersionSize, '\0');
		if (stream.readRawData(assetsVersion.data(), assetsVersionSize) != assetsVersionSize
			|| assetsVersion != VarGetStr(global::_app->setting_minecraft_assets_version).QStr().toUtf8())
			return Reject("version");

		stream >> hashSize;
		QByteArray hash(hashSize, '\0');
		if (stream.status() != QDataStream::Ok || !hashSize || stream.readRawData(hash.data(), hashSize) != hashSize || hash != midataHash)
			return Reject("midata");

		stream >> sourceSize;
		stream >> sourceModified;
		stream >> packFormat;
		stream >> hasMaterials;
		stream >> hasNormals;
		if (stream.status() != QDataStream::Ok)
			return Reject("sheet size");

		const Source sourceInfo = SourceInfo();
		if (sourceInfo.size >= 0 && (sourceInfo.size != sourceSize || sourceInfo.modified != sourceModified))
			return Reject("source changed");

		return true;
	}

	// Load a PNG record as a sprite
	BoolType PackCache::ReadSprite(IntType& id, CachedFrame* previous, QHash<QByteArray, IntType>* shared)
	{
		qint64 size = 0;
		stream >> size;
		if (stream.status() != QDataStream::Ok || size < 0 || size > PACK_CACHE_MAX_IMAGE_BYTES)
			return false;

		id = null_;
		if (!size)
			return true;

		QByteArray png((int)size, '\0');
		if (stream.readRawData(png.data(), (int)size) != size)
			return false;

		// Reuse the sprite when the previous frame has the same encoded pixels
		if (previous && previous->png == png)
		{
			id = previous->id;
			return true;
		}

		QByteArray hash;
		if (shared)
		{
			hash = QCryptographicHash::hash(png, QCryptographicHash::Sha256);
			const auto existing = shared->constFind(hash);
			if (existing != shared->constEnd())
			{
				id = existing.value();
				return true;
			}
		}

		QBuffer buffer(&png);
		if (!buffer.open(QIODevice::ReadOnly))
			return false;

		QPngHandler reader;
		reader.setDevice(&buffer);
		QImage image;
		if (!reader.read(&image))
			return false;

		auto sprite = new Sprite(image, {});
		sprites.append(sprite);
		id = sprite->id;

		if (previous)
			*previous = { id, png };

		if (shared)
			shared->insert(hash, id);

		return true;
	}

	// Read a length-prefixed UTF-8 key
	BoolType PackCache::ReadString(StringType& value)
	{
		quint16 size = 0;
		stream >> size;
		if (stream.status() != QDataStream::Ok)
			return false;

		QByteArray data(size, '\0');
		if (size && stream.readRawData(data.data(), size) != size)
			return false;

		value = QString::fromUtf8(data);

		return true;
	}

	// Validate cached block JSON and restore the file and hash maps
	BoolType PackCache::ReadBlockJsons(Map& files, Map& hashes)
	{
		quint64 baselineHash = 0;
		qint32 count = 0;
		stream >> baselineHash >> count;
		if (stream.status() != QDataStream::Ok || count < 0)
			return false;

		quint64 expectedHash = 0;
		if (res->id != global::mc_res)
			expectedHash = ObjType(obj_resource, global::mc_res)->block_json_hash;
		
		if (baselineHash != expectedHash)
			return false;

		for (qint32 i = 0; i < count; i++)
		{
			StringType key;
			if (!ReadString(key) || files.Contains(key))
				return false;

			quint64 hash = 0;
			quint32 size = 0;
			stream >> hash >> size;
			if (stream.status() != QDataStream::Ok || size > stream.device()->bytesAvailable())
				return false;

			QByteArray json(size, '\0');
			if (stream.readRawData(json.data(), size) != size || quint64(JsonStringHash(json)) != hash)
				return false;

			hashes.Set(key, { IntType(hash), 0 });
			files.Set(key, { StringType(QString::fromUtf8(json)), 0 });
		}

		return true;
	}

	// Read and validate block texture depth values
	BoolType PackCache::ReadDepthList(IntType page, List*& list)
	{
		qint32 count = 0;
		stream >> count;
		if (stream.status() != QDataStream::Ok || slotStart[page] < 0 || count < slotStart[page] || count > slotCapacity[page])
			return false;

		list = new List();
		for (qint32 i = 0; i < count; i++)
		{
			uchar value = 0;
			stream >> value;
			if (stream.status() != QDataStream::Ok || value > e_block_depth_DEPTH2)
				return false;

			list->vec.append({ (IntType)value, 0 });
		}

		slotEnd[page] = count;

		return true;
	}

	// Restore sprites by name
	BoolType PackCache::ReadSpriteMap(Map*& map)
	{
		qint32 count = 0;
		stream >> count;
		if (stream.status() != QDataStream::Ok || count < 0)
			return false;

		map = new Map();
		for (qint32 i = 0; i < count; i++)
		{
			StringType key;
			IntType value = null_;
			if (!ReadString(key) || !ReadSprite(value))
				return false;

			map->Set(key, { value, 0 });
		}

		return true;
	}

	// Restore named UV rectangles
	BoolType PackCache::ReadUvMap(Map*& map)
	{
		qint32 count = 0;
		stream >> count;
		if (stream.status() != QDataStream::Ok || count < 0)
			return false;

		map = new Map();
		for (qint32 i = 0; i < count; i++)
		{
			StringType key;
			ArrType values;
			if (!ReadString(key))
				return false;

			for (IntType j = 0; j < 4; j++)
			{
				RealType value = 0;
				stream >> value;
				values[j] = value;
			}

			if (stream.status() != QDataStream::Ok)
				return false;

			map->Set(key, { values, 0 });
		}

		return true;
	}

	// Read diffuse, material and normal sheet images
	BoolType PackCache::ReadSheets(IntType count, ArrType& diffuse, ArrType& material, ArrType& normal, BoolType reuseFrames)
	{
		CachedFrame previous[e_texture_channel_amount];
		for (IntType i = 0; i < count; i++)
		{
			IntType diffuseId = null_, materialId = null_, normalId = null_;
			if (!ReadSprite(diffuseId, reuseFrames ? &previous[e_texture_channel_DIFFUSE] : nullptr))
				return false;

			if (!ReadSprite(materialId, reuseFrames ? &previous[e_texture_channel_MATERIAL] : nullptr))
				return false;

			if (!ReadSprite(normalId, reuseFrames ? &previous[e_texture_channel_NORMAL] : nullptr))
				return false;

			diffuse[i] = diffuseId;
			material[i] = materialId;
			normal[i] = normalId;
		}

		return true;
	}

	// Read a sequence of sprite images
	BoolType PackCache::ReadSprites(IntType count, ArrType& images)
	{
		for (IntType i = 0; i < count; i++)
		{
			IntType image = null_;
			if (!ReadSprite(image))
				return false;

			images[i] = image;
		}

		return true;
	}

	// Read model textures in the asset list order
	BoolType PackCache::ReadModelTextures(QVector<ArrType>& modelSprites)
	{
		QHash<QByteArray, IntType> shared;
		for (IntType i = 0; i < modelTextures->vec.size(); i++)
		{
			IntType diffuse = null_, material = null_, normal = null_;
			if (!ReadSprite(diffuse, nullptr, &shared) ||
				!ReadSprite(material, nullptr, &shared) ||
				!ReadSprite(normal, nullptr, &shared))
				return false;

			modelSprites.append(ArrType::From({ diffuse, material, normal }));
		}

		return true;
	}

	// Reconstruct packed indices as the custom texture names are read
	BoolType PackCache::ReadCustomSlots(std::unique_ptr<Map>& customSlotMap)
	{
		for (IntType page : { e_block_sheet_STATIC16, e_block_sheet_ANIMATED })
		for (IntType slot = slotStart[page]; slot < slotEnd[page]; slot++)
		{
			if (!customSlotMap)
				customSlotMap = std::make_unique<Map>();

			StringType key;
			if (!ReadString(key) || key.IsEmpty() || customSlotMap->Contains(key))
				return false;

			const IntType index = slot * e_block_sheet_amount + page;
			customSlotMap->Set(key, { index, 0 });
		}

		return true;
	}

	// Validate the cache and load its assets into the resource
	BoolType PackCache::Load(QFile& file)
	{
		DEBUG("Loading pack cache from " + file.fileName());

		QByteArray midataHash = MidataHash();
		if (!modelTextures || midataHash.isEmpty())
			return Reject("assets");

		if (!file.open(QIODevice::ReadOnly))
			return Reject("file");

		stream.setDevice(&file);

		qint32 packFormat = 0;
		quint8 hasMaterials = 0;
		quint8 hasNormals = 0;
		if (!ReadHeader(midataHash, packFormat, hasMaterials, hasNormals))
			return false;

		// Read into temporary assets
		List* staticDepth = nullptr;
		List* animatedDepth = nullptr;
		Map* particleMap = nullptr;
		Map* particleAtlasMap = nullptr;
		Map* particleUvsMap = nullptr;
		Map* particlePixelUvsMap = nullptr;

		while (true)
		{
			QVector<ArrType> modelSprites;
			ArrType blockDiffuse, blockMaterial, blockNormal;
			ArrType animatedDiffuse, animatedMaterial, animatedNormal;
			ArrType itemDiffuse, itemMaterial, itemNormal, particles, moons;
			IntType packImage = null_, grass = null_, foliage = null_, dryFoliage = null_;
			IntType sun = null_, clouds = null_, glintArmor = null_, glintItem = null_;

			if (!ReadSprite(packImage))
				break;

			if (!ReadModelTextures(modelSprites))
				break;

			if (!ReadSheets(e_block_sheet_static_amount, blockDiffuse, blockMaterial, blockNormal))
				break;

			qint32 animatedFrames = 0;
			stream >> animatedFrames;
			if (stream.status() != QDataStream::Ok ||
				animatedFrames != VarGetInt(global::minecraft_block_animated_sheet_frame_count) ||
				animatedFrames < 0 ||
				!ReadSheets(animatedFrames, animatedDiffuse, animatedMaterial, animatedNormal, true))
				break;

			if (!ReadDepthList(e_block_sheet_STATIC16, staticDepth) || !ReadDepthList(e_block_sheet_ANIMATED, animatedDepth))
				break;

			if (!ReadSprite(grass) || !ReadSprite(foliage) || !ReadSprite(dryFoliage))
				break;

			if (!ReadSheets(e_item_sheet_amount, itemDiffuse, itemMaterial, itemNormal) || !ReadSprites(2, particles))
				break;

			if (!ReadSpriteMap(particleMap) ||
				!ReadSpriteMap(particleAtlasMap) ||
				!ReadUvMap(particleUvsMap) ||
				!ReadUvMap(particlePixelUvsMap))
				break;

			if (!ReadSprite(sun) || !ReadSprites(8, moons) ||
				!ReadSprite(clouds) || !ReadSprite(glintArmor) || !ReadSprite(glintItem))
				break;

			auto blockJsonMap = std::make_unique<Map>();
			auto blockJsonHashMap = std::make_unique<Map>();
			if (!ReadBlockJsons(*blockJsonMap, *blockJsonHashMap))
				break;

			std::unique_ptr<Map> customSlotMap;
			if (!ReadCustomSlots(customSlotMap))
				break;

			if (stream.status() != QDataStream::Ok || !stream.atEnd())
				break;

			auto diffuseMap = new Map();
			auto materialMap = new Map();
			auto normalMap = new Map();
			for (IntType i = 0; i < modelTextures->vec.size(); i++)
			{
				VarType name = modelTextures->Value(i);
				diffuseMap->Set(name, { modelSprites[i].Value(0), 0 });
				materialMap->Set(name, { modelSprites[i].Value(1), 0 });
				normalMap->Set(name, { modelSprites[i].Value(2), 0 });
			}

			// Apply fully validated assets
			res->pack_format = (IntType)packFormat;
			res->pack_has_materials = hasMaterials != 0;
			res->pack_has_normals = hasNormals != 0;
			res->block_preview_texture = packImage;

			res_clear_model_textures(res->id);
			res->model_texture_map = diffuseMap->id;
			res->model_texture_material_map = materialMap->id;
			res->model_texture_normal_map = normalMap->id;

			res->block_sheet_texture = blockDiffuse;
			res->block_sheet_texture[e_block_sheet_ANIMATED] = animatedDiffuse;
			res->block_sheet_texture_material = blockMaterial;
			res->block_sheet_texture_material[e_block_sheet_ANIMATED] = animatedMaterial;
			res->block_sheet_texture_normal = blockNormal;
			res->block_sheet_texture_normal[e_block_sheet_ANIMATED] = animatedNormal;
			res->block_sheet_animated_diffuse = true;
			res->block_sheet_animated_material = true;
			res->block_sheet_animated_normal = true;
			res->block_sheet_depth_list = staticDepth->id;
			res->block_sheet_ani_depth_list = animatedDepth->id;

			res->colormap_grass_texture = grass;
			res->colormap_foliage_texture = foliage;
			res->colormap_dry_foliage_texture = dryFoliage;

			res->item_sheet_texture = itemDiffuse;
			res->item_sheet_texture_material = itemMaterial;
			res->item_sheet_texture_normal = itemNormal;

			res->particles_texture = particles;
			res->particle_texture_map = particleMap->id;
			res->particle_texture_atlas_map = particleAtlasMap->id;
			res->particle_texture_uvs_map = particleUvsMap->id;
			res->particle_texture_pixeluvs_map = particlePixelUvsMap->id;

			res->sun_texture = sun;
			res->moon_textures = moons;
			res->clouds_texture = clouds;

			res->glint_armor_texture = glintArmor;
			res->glint_item_texture = glintItem;

			if (res->block_json_map != null_)
				ds_map_destroy(res->block_json_map);
			if (res->block_json_hash_map != null_)
				ds_map_destroy(res->block_json_hash_map);
			if (res->block_texture_slot_map != null_)
				ds_map_destroy(res->block_texture_slot_map);

			res->block_json_hash = BlockJsonHash(blockJsonHashMap.get());
			res->block_json_map = blockJsonMap.release()->id;
			res->block_json_hash_map = blockJsonHashMap.release()->id;
			res->block_texture_slot_map = customSlotMap ? customSlotMap.release()->id : null_;

			FreeCpuData();

			sprites.clear();

			DEBUG("Pack cache loaded");

			return true;
		}

		delete staticDepth;
		delete animatedDepth;
		delete particleMap;
		delete particleAtlasMap;
		delete particleUvsMap;
		delete particlePixelUvsMap;

		return Reject("payload");
	}

	// Write the cache identity and resource pack flags
	BoolType PackCache::WriteHeader(const QByteArray& midataHash)
	{
		const QByteArray assetsVersion = VarGetStr(global::_app->setting_minecraft_assets_version).QStr().toUtf8();
		const Source sourceInfo = SourceInfo();
		stream << PACK_CACHE_FORMAT;
		stream << (quint16)assetsVersion.size();
		if (stream.writeRawData(assetsVersion.constData(), assetsVersion.size()) != assetsVersion.size())
			return false;

		stream << (quint8)midataHash.size();
		if (stream.writeRawData(midataHash.constData(), midataHash.size()) != midataHash.size())
			return false;

		stream << sourceInfo.size;
		stream << sourceInfo.modified;
		stream << (qint32)VarGetInt(res->pack_format);
		stream << (quint8)res->pack_has_materials;
		stream << (quint8)res->pack_has_normals;

		return stream.status() == QDataStream::Ok;
	}

	// Capture the pixels and their position in the file
	BoolType PackCache::WriteSprite(IntType id, SheetFrame* previous)
	{
		const IntType channel = previous ? previous->channel : -1;
		if (previous && id != null_ && previous->id == id)
		{
			// A repeated frame reuses the last PNG for its channel
			write.images.append({ write.data.size(), channel, {} });
			return true;
		}

		const Sprite* sprite = FindSprite(id);
		QImage image = SpriteImage(sprite);
		if (image.isNull())
		{
			// A later save must not overwrite a cache with missing GPU-only sheets
			if (sprite && !sprite->frames.isEmpty() && sprite->frames[0]->freeCpuData)
				return false;

			stream << qint64(0);
			return stream.status() == QDataStream::Ok;
		}

		if (previous)
			previous->id = id;

		write.images.append({ write.data.size(), channel, std::move(image) });
		return true;
	}

	// Store short UTF-8 keys
	BoolType PackCache::WriteString(const StringType& value)
	{
		QByteArray data = value.QStr().toUtf8();
		if (data.size() > UINT16_MAX)
			return false;

		stream << (quint16)data.size();
		return data.isEmpty() || stream.writeRawData(data.constData(), data.size()) == data.size();
	}

	// Save block JSON files and their hashes
	BoolType PackCache::WriteBlockJsons()
	{
		const Map* files = FindMap(res->block_json_map);
		const Map* hashes = FindMap(res->block_json_hash_map);
		qint32 count = 0;
		if (files && hashes)
			count = files->map.size();

		quint64 baselineHash = 0;
		if (res->id != global::mc_res)
			baselineHash = ObjType(obj_resource, global::mc_res)->block_json_hash;

		stream << baselineHash << count;
		if (!count)
			return stream.status() == QDataStream::Ok;

		for (auto it = files->map.constBegin(); it != files->map.constEnd(); ++it)
		{
			const QByteArray json = it.value().value.ToStr().ToUtf8();
			if (!WriteString(it.key().ToStr()))
				return false;

			stream << quint64(hashes->Value(it.key()).ToInt()) << quint32(json.size());
			if (stream.writeRawData(json.constData(), json.size()) != json.size())
				return false;
		}

		return stream.status() == QDataStream::Ok;
	}

	// Store block texture depth values
	BoolType PackCache::WriteDepthList(IntType page, IntType id)
	{
		const List* list = FindList(id);
		if (!list)
			return false;

		const qint32 count = list->vec.size();
		if (slotStart[page] < 0 || count < slotStart[page] || count > slotCapacity[page])
			return false;

		stream << count;
		for (qint32 i = 0; i < count; i++)
			stream << (uchar)VarGetInt(list->Value(i));

		slotEnd[page] = count;

		return stream.status() == QDataStream::Ok;
	}

	// Store sprites by name
	BoolType PackCache::WriteSpriteMap(IntType id)
	{
		Map* map = FindMap(id);
		if (!map)
		{
			stream << (qint32)0;
			return stream.status() == QDataStream::Ok;
		}

		qint32 count = map->map.size();
		stream << count;
		if (count < 0)
			return false;

		for (auto it = map->map.cbegin(); it != map->map.cend(); it++)
			if (!WriteString(it.key().ToStr()) || !WriteSprite(it.value().value))
				return false;

		return true;
	}

	// Store named UV rectangles
	BoolType PackCache::WriteUvMap(IntType id)
	{
		Map* map = FindMap(id);
		if (!map)
		{
			stream << (qint32)0;
			return stream.status() == QDataStream::Ok;
		}

		qint32 count = map->map.size();
		stream << count;
		if (count < 0)
			return false;

		for (auto it = map->map.cbegin(); it != map->map.cend(); it++)
		{
			if (!it.value().value.IsArray() || !WriteString(it.key().ToStr()))
				return false;

			const ArrType& values = it.value().value.Arr();
			if (values.Size() != 4)
				return false;

			for (IntType j = 0; j < 4; j++)
				stream << VarGetReal(values.Value(j));
		}

		return stream.status() == QDataStream::Ok;
	}

	// Write diffuse, material and normal sheet images
	BoolType PackCache::WriteSheets(IntType count, const ArrType& diffuse, const ArrType& material, const ArrType& normal, BoolType reuseFrames)
	{
		SheetFrame prevDiffuse = { e_texture_channel_DIFFUSE };
		SheetFrame prevMaterial = { e_texture_channel_MATERIAL };
		SheetFrame prevNormal = { e_texture_channel_NORMAL };
		for (IntType i = 0; i < count; i++)
		{
			if (!WriteSprite(diffuse.Value(i), reuseFrames ? &prevDiffuse : nullptr))
				return false;

			if (!WriteSprite(material.Value(i), reuseFrames ? &prevMaterial : nullptr))
				return false;

			if (!WriteSprite(normal.Value(i), reuseFrames ? &prevNormal : nullptr))
				return false;
		}

		return true;
	}

	// Write a sequence of sprite images
	BoolType PackCache::WriteSprites(IntType count, const ArrType& images)
	{
		for (IntType i = 0; i < count; i++)
			if (!WriteSprite(images.Value(i)))
				return false;

		return true;
	}

	// Write model textures in the asset list order
	BoolType PackCache::WriteModelTextures()
	{
		QHash<IntType,int> first;
		auto capture=[&](IntType id)
		{
			const int before=write.images.size();
			if(!WriteSprite(id))return false;
			if(write.images.size()!=before+1||write.images[before].pixels.isNull()||id<=0)
				return true;
			auto& image=write.images[before];
			const auto previous=first.constFind(id);
			if(previous==first.constEnd())
				first.insert(id,before);
			else
			{
				auto& original=write.images[previous.value()];
				if(original.channel<0&&image.channel<0&&!original.pixels.isNull()&&
					original.pixels.cacheKey()==image.pixels.cacheKey())
				{
					image.aliasOf=previous.value();
					++original.aliasUses;
				}
			}
			return true;
		};
		for (IntType i = 0; i < modelTextures->vec.size(); i++)
		{
			VarType name = modelTextures->Value(i);
			if (!capture(DsMap(res->model_texture_map).Value(name)) ||
				!capture(DsMap(res->model_texture_material_map).Value(name)) ||
				!capture(DsMap(res->model_texture_normal_map).Value(name)))
				return false;
		}

		return true;
	}

	// Write custom texture names in sheet order
	BoolType PackCache::WriteCustomSlots()
	{
		const Map* slotMap = FindMap(res->block_texture_slot_map);
		const IntType count =
			(slotEnd[e_block_sheet_STATIC16] - slotStart[e_block_sheet_STATIC16]) +
			(slotEnd[e_block_sheet_ANIMATED] - slotStart[e_block_sheet_ANIMATED]);
		
		if (count != (slotMap ? slotMap->map.size() : 0))
			return false;
		
		if (!count)
			return stream.status() == QDataStream::Ok;

		QMap<IntType, StringType> names;
		for (auto it = slotMap->map.constBegin(); it != slotMap->map.constEnd(); ++it)
			names.insert(it.value().value.ToInt(), it.key().ToStr());

		for (IntType page : { e_block_sheet_STATIC16, e_block_sheet_ANIMATED })
		for (IntType slot = slotStart[page]; slot < slotEnd[page]; slot++)
		{
			const IntType index = slot * e_block_sheet_amount + page;
			const auto name = names.constFind(index);
			if (name == names.constEnd() || !WriteString(name.value()))
				return false;
		}

		return stream.status() == QDataStream::Ok;
	}

	// Snapshot metadata and sprite images before handing them to the worker
	void PackCache::Save(const QString& filename)
	{
		QByteArray midataHash = MidataHash();
		if (!modelTextures || midataHash.isEmpty())
			return;

		QBuffer buffer(&write.data);
		if (!buffer.open(QIODevice::WriteOnly))
			return;

		stream.setDevice(&buffer);

		while (true)
		{
			if (!WriteHeader(midataHash))
				break;

			// Write processed textures
			if (!WriteSprite(res->block_preview_texture) || !WriteModelTextures() ||
				!WriteSheets(e_block_sheet_static_amount, res->block_sheet_texture,
					res->block_sheet_texture_material, res->block_sheet_texture_normal))
				break;

			const qint32 animatedFrames = VarGetInt(global::minecraft_block_animated_sheet_frame_count);
			stream << animatedFrames;
			if (!res->block_sheet_texture[e_block_sheet_ANIMATED].IsArray() ||
				!res->block_sheet_texture_material[e_block_sheet_ANIMATED].IsArray() ||
				!res->block_sheet_texture_normal[e_block_sheet_ANIMATED].IsArray())
				break;

			const ArrType& diffuse = res->block_sheet_texture[e_block_sheet_ANIMATED].Arr();
			const ArrType& material = res->block_sheet_texture_material[e_block_sheet_ANIMATED].Arr();
			const ArrType& normal = res->block_sheet_texture_normal[e_block_sheet_ANIMATED].Arr();
			if (diffuse.Size() != animatedFrames || material.Size() != animatedFrames ||
				normal.Size() != animatedFrames || !WriteSheets(animatedFrames, diffuse, material, normal, true))
				break;

			if (!WriteDepthList(e_block_sheet_STATIC16, res->block_sheet_depth_list) ||
				!WriteDepthList(e_block_sheet_ANIMATED, res->block_sheet_ani_depth_list))
				break;

			if (!WriteSprite(res->colormap_grass_texture) ||
				!WriteSprite(res->colormap_foliage_texture) ||
				!WriteSprite(res->colormap_dry_foliage_texture))
				break;

			if (!WriteSheets(e_item_sheet_amount, res->item_sheet_texture,
					res->item_sheet_texture_material, res->item_sheet_texture_normal) ||
				!WriteSprites(2, res->particles_texture))
				break;

			if (!WriteSpriteMap(res->particle_texture_map) ||
				!WriteSpriteMap(res->particle_texture_atlas_map) ||
				!WriteUvMap(res->particle_texture_uvs_map) ||
				!WriteUvMap(res->particle_texture_pixeluvs_map))
				break;

			if (!WriteSprite(res->sun_texture) || !WriteSprites(8, res->moon_textures) ||
				!WriteSprite(res->clouds_texture) || !WriteSprite(res->glint_armor_texture) ||
				!WriteSprite(res->glint_item_texture))
				break;

			if (!WriteBlockJsons() || !WriteCustomSlots())
				break;

			if (stream.status() != QDataStream::Ok)
				break;

			stream.setDevice(nullptr);
			buffer.close();
			write.filename = QFileInfo(filename).absoluteFilePath();
			const QString root=qEnvironmentVariable("MINEIMATOR_NATIVE_PACK_ALIAS_ROOT");
			if(!root.isEmpty())
			{
				const QString label=res->id==global::mc_res?QString("base"):QFileInfo(res->filename.ToStr().QStr()).completeBaseName();
				if(label=="base"||label=="alias-sparse"||label=="alias-rich"||label=="alias-unique")
				{
					write.stageRoot=root;
					write.stageLabel=label;
				}
			}

			if (!packCacheWriter)
			{
				packCacheWriter = new PackCacheWriter;
				packCacheWriter->setObjectName("Pack cache writer");
				packCacheWriter->start();
			}

			packCacheWriter->Enqueue(std::move(write));

			FreeCpuData();

			return;
		}

		stream.setDevice(nullptr);
	}

	// Encode the captured PNGs between metadata records and commit the completed file
	BoolType PackCacheWrite::Write()
	{
		if (!QDir().mkpath(QFileInfo(filename).absolutePath()))
			return false;

		QSaveFile file(filename);
		if (!file.open(QIODevice::WriteOnly))
			return false;

		QDataStream stream(&file);
		QByteArray previous[e_texture_channel_amount];
		QHash<int,QByteArray> retained;
		stageEncodes=stageAliases=stageFallbacks=stageEncodeNs=0;
		int offset = 0;
		for(int index=0;index<images.size();++index)
		{
			Image& image=images[index];
			const int size = image.offset - offset;
			if (size && stream.writeRawData(data.constData() + offset, size) != size)
				return false;

			QByteArray png;
			bool reused=false;
			if(useAliases&&image.aliasOf>=0)
			{
				if(image.aliasOf>=index)return false;
				auto& original=images[image.aliasOf];
				if(original.aliasUses<=0)return false;
				const auto found=retained.constFind(image.aliasOf);
				if(found!=retained.constEnd())
				{
					png=found.value();
					reused=true;
					++stageAliases;
				}
				else ++stageFallbacks;
				if(--original.aliasUses==0)retained.remove(image.aliasOf);
			}
			if(reused)
				image.pixels={};
			else if(image.pixels.isNull())
			{
				if(image.channel<0||image.channel>=e_texture_channel_amount)return false;
				png=previous[image.channel];
			}
			else
			{
				QBuffer buffer(&png);
				if (!buffer.open(QIODevice::WriteOnly))
					return false;

				// Use DEFLATE level 1 for large atlases
				QPngHandler writer;
				writer.setDevice(&buffer);
				if (image.pixels.sizeInBytes() >= 4 * 1024 * 1024)
					writer.setOption(QImageIOHandler::CompressionRatio, 11);

				QElapsedTimer encoder;
				if(!stageRoot.isEmpty())encoder.start();
				if (!writer.write(image.pixels))
					return false;
				++stageEncodes;
				if(encoder.isValid())stageEncodeNs+=encoder.nsecsElapsed();

				image.pixels = {};
				if (image.channel >= 0)
					previous[image.channel] = png;
			}
			if(useAliases&&image.aliasUses>0)retained.insert(index,png);

			stream << qint64(png.size());
			if (stream.writeRawData(png.constData(), png.size()) != png.size())
				return false;

			offset = image.offset;
		}

		if(!retained.isEmpty())return false;
		const int size = data.size() - offset;
		if (size && stream.writeRawData(data.constData() + offset, size) != size)
			return false;

		return stream.status() == QDataStream::Ok && file.commit();
	}

	void res_save_pack_cache(Scope<obj_resource> self, StringType filename)
	{
		PackCache cache(self.object);
		cache.Save(filename.QStr());
	}

	BoolType res_load_pack_cache(Scope<obj_resource> self, StringType filename)
	{
		QFile file(filename.QStr());
		PackCache cache(self.object);
		return cache.Load(file);
	}
}
