#include "World.hpp"
#include "NBT.hpp"
#include "PackedPalette.hpp"
#include "PreviewLight.hpp"
#include "LegacyChunk.hpp"

#include <bitset>

namespace CppProject
{
	static void CopyLegacyBiomes(Section& section)
	{
		const Heap<uint16_t>& biomes = section.chunk->legacyBiomes;
		LegacyBiomeRange range = LegacySectionBiomes(biomes.Size(), section.chunkIndex + CHUNK_SECTION_MIN);
		if (!range.count)
			return;

		section.preview.biomeIndices.Alloc(range.count, false);
		memcpy(section.preview.biomeIndices.data, biomes.Data() + range.offset, range.count * sizeof(uint16_t));
	}

	uint8_t Section::blockFaceBaseLight[Chunk::FaceDirectionAmount] = {
		15, // Right
		18, // Left
		26, // Up
		10, // Down
		15, // Front
		12, // Back
	};

	Section::Section(Chunk* chunk, IntType y, const WorldBox& box) :
		chunk(chunk), region(chunk->region), chunkIndex(y - CHUNK_SECTION_MIN)
	{
		if (box.active) // Builder section
		{
			// Check section box with given selection
			WorldVec fullSize = WorldVec(SECTION_SIZE, SECTION_SIZE, SECTION_SIZE);
			WorldVec worldPos = region->pos + chunk->regionPos + WorldVec(0, chunkIndex * SECTION_SIZE, 0);

			if (!box.Intersects({ worldPos, worldPos + fullSize }))
				return;

			// Find dimensions of subsection within selection and allocate data
			WorldVec offsetStart = box.start - worldPos;
			WorldVec offsetEnd = (worldPos + fullSize) - box.end;
			blockStart = {
				std::max((int)offsetStart.x, 0),
				std::max((int)offsetStart.y, 0),
				std::max((int)offsetStart.z, 0)
			};
			blockEnd = fullSize - WorldVec(
				std::max((int)offsetEnd.x, 0),
				std::max((int)offsetEnd.y, 0),
				std::max((int)offsetEnd.z, 0)
			);

			InitBuilderData(worldPos, blockEnd - blockStart);

			// Add to builder list
			IntType sectionX, sectionY, sectionZ, sectionPos;
			WorldVec builderPos = worldPos - (box.start - WorldVec(Builder::offset.x, Builder::offset.z, Builder::offset.y));
			sectionX = builderPos.x >> 4;
			sectionY = builderPos.z >> 4;
			sectionZ = builderPos.y >> 4;
			sectionPos = sectionZ * Builder::sectionsXY + sectionY * Builder::sectionsNum.x + sectionX;

			Builder::sections[sectionPos] = this;
		}
		else // Preview section
		{
			dataType = PREVIEW;

			// Region position adjusted to positive Y
			preview.regionPos = { chunk->regionPos.x, chunk->regionPos.y + chunkIndex * SECTION_SIZE, chunk->regionPos.z };

			// Hide naturally occuring bedrock
			preview.hideBedrock = (y <= 0 || (region->dimName == "the_nether" && y == 7));

			// Enable section in GetPreviewState
			IntType regionIndex = chunkIndex * REGION_SECTIONS_XZ + chunk->z * REGION_SIZE_CHUNKS + chunk->x;
			region->loadedSections[regionIndex] = this;
			preview.singleBlockStyle = BlockStyle::airStyle;
			preview.singleState = { false, false, false, 0 };

			blockStart = { 0, 0, 0 };
			blockEnd = { SECTION_SIZE, SECTION_SIZE, SECTION_SIZE };
		}
	}

	BoolType Section::Load(NbtCompound* nbt, Chunk::Format format)
	{
		if (dataType == NONE)
			return true;

		try
		{
			if (format > Chunk::JAVA_1_2)
			{
				if (dataType == PREVIEW) // Allocate data for preview and read light levels
				{
					preview.states.Alloc(SECTION_SIZE3);

					// Parse SkyLight
					if (nbt->HasKey("SkyLight"))
					{
						preview.hasLight = true;
						const Heap<int8_t>& skyLightArray = nbt->ByteArray("SkyLight");
						if (skyLightArray.Size() < SECTION_SIZE3 / 2)
							throw QString("Truncated section sky light");

						for (IntType i = 0; i < SECTION_SIZE3 / 2; i++)
						{
							IntType i2 = i * 2;
							preview.states[i2].value = skyLightArray.Value(i) & 15;
							preview.states[i2 + 1].value = (skyLightArray.Value(i) >> 4) & 15;
						}
					}

					// Parse BlockLight
					if (nbt->HasKey("BlockLight"))
					{
						preview.hasLight = true;
						const Heap<int8_t>& blockLightArray = nbt->ByteArray("BlockLight");
						if (blockLightArray.Size() < SECTION_SIZE3 / 2)
							throw QString("Truncated section block light");

						for (IntType i = 0; i < SECTION_SIZE3 / 2; i++)
						{
							IntType i2 = i * 2;
							preview.states[i2].value += blockLightArray.Value(i) & 15;
							preview.states[i2 + 1].value += (blockLightArray.Value(i) >> 4) & 15;
						}
					}
				}

				// Find key names
				NbtCompound* blocksRoot = nbt;
				StringType blockPaletteName, blockDataName;
				if (format >= Chunk::Format::JAVA_1_18)
				{
					blockPaletteName = "palette";
					blockDataName = "data";

					if (nbt->HasKey("block_states"))
						blocksRoot = nbt->Compound("block_states");
					else
					{
						preview.states.FreeData();
						return true;
					}
				}
				else
				{
					blockPaletteName = "Palette";
					blockDataName = "BlockStates";
				}

				if (dataType == BUILDER) // Parse blocks for builder
					ParseBlockPaletteBuilder(blocksRoot, blockPaletteName, blockDataName, format);
				
				else // Parse blocks and biomes for preview
				{
					ParseBlockPalettePreview(blocksRoot, blockPaletteName, blockDataName, format);
					ParseBiomePalettePreview(nbt, format);
				}
			}

			// Legacy block arrays
			else
			{
				const Heap<int8_t>& blocksArray = nbt->ByteArray("Blocks");
				const Heap<int8_t>& dataArray = nbt->ByteArray("Data");
				IntType arraySize = format == Chunk::PRE_JAVA_1_2 ? SECTION_SIZE2 * 128 : SECTION_SIZE3;
				if (blocksArray.Size() < arraySize || dataArray.Size() < arraySize / 2)
					throw QString("Truncated legacy section blocks");

				const Heap<int8_t>* skyLightArray = nullptr;
				const Heap<int8_t>* blockLightArray = nullptr;
				const Heap<int8_t>* addArray = nullptr;
				if (nbt->HasKey("Add"))
				{
					addArray = &nbt->ByteArray("Add");
					if (addArray->Size() < arraySize / 2)
						throw QString("Truncated legacy block ID array");
				}

				// Pre Java 1.2 uses a single array for the chunk, so we add the section's y as offset
				IntType offset = 0;
				if (format == Chunk::Format::PRE_JAVA_1_2)
					offset = (chunkIndex + CHUNK_SECTION_MIN) * SECTION_SIZE;
				
				if (dataType == PREVIEW) // Allocate data for preview
				{
					skyLightArray = &nbt->ByteArray("SkyLight");
					blockLightArray = &nbt->ByteArray("BlockLight");
					if (skyLightArray->Size() < arraySize / 2 || blockLightArray->Size() < arraySize / 2)
						throw QString("Truncated legacy section light");

					preview.states.Alloc(SECTION_SIZE3);
					preview.blockStyleIndices.Alloc(SECTION_SIZE3);
					preview.hasLight = true;

					CopyLegacyBiomes(*this);
					if (!preview.biomeIndices.Size())
						preview.singleBiomeIndex = Preview::mcBiomeIdIndexMap.value("plains");
				}

				for (uint8_t x = blockStart.x; x < blockEnd.x; x++)
				for (uint8_t y = blockStart.y; y < blockEnd.y; y++)
				for (uint8_t z = blockStart.z; z < blockEnd.z; z++)
				{
					uint16_t blockIndex = y * SECTION_SIZE2 + z * SECTION_SIZE + x; // YZX order
					IntType arrayIndex;
					if (format == Chunk::Format::PRE_JAVA_1_2)
						arrayIndex = (x * SECTION_SIZE + z) * 128 + y + offset; // XZY order
					else
						arrayIndex = blockIndex; // YZX order

					IntType arrayIndexHalf = arrayIndex >> 1;
					uint16_t legacyId = LegacyBlockId(uint8_t(blocksArray.Value(arrayIndex)),
						addArray ? uint8_t(addArray->Value(arrayIndexHalf)) : 0, arrayIndex & 1);
					uint8_t legacyData = dataArray.Value(arrayIndexHalf);

					// Parse data
					if (arrayIndex & 1) // Upper bits
						legacyData >>= 4;
					else // Lower bits
						legacyData &= 15;

					if (dataType == BUILDER) // Legacy id+data to block and state id
					{
						IntType builderIndex = (y - blockStart.y) * builder.sizeXY + (z - blockStart.z) * builder.size.x + (x - blockStart.x); // YZX order
						if (legacyId > 0 && legacyId < 256 && global::legacy_block_set[legacyId]) // Non-air
						{
							StringType mcId = global::legacy_block_mc_id[legacyId][legacyData];
							if (obj_block* block = Builder::mcBlockIdObjMap.value(mcId, nullptr))
							{
								if (block->timeline)
									chunk->numTimelines++;
								
								builder.paletteIndices[builderIndex] = AddBuilderState({
									(uint16_t)block->block_id,
									(uint16_t)global::legacy_block_state_id[legacyId][legacyData].ToInt(),
									false
								});
							}
						}
						else // Air
							builder.paletteIndices[builderIndex] = AddBuilderState({ 0, 0, false });
					}
					else // Preview
					{
						// Parse light
						uint8_t skyLight = skyLightArray->Value(arrayIndexHalf);
						uint8_t blockLight = blockLightArray->Value(arrayIndexHalf);
						if (arrayIndex & 1) // Upper bits
						{
							skyLight >>= 4;
							blockLight >>= 4;
						}
						else // Lower bits
						{
							skyLight &= 15;
							blockLight &= 15;
						}

						// Parse block
						if (uint16_t blockStyleIndex = legacyId < 256 ? Preview::filteredMcLegacyBlockIdStyleIndex[legacyId][legacyData] : 0) // Non-air
						{
							preview.blockStyleIndices[blockIndex] = blockStyleIndex;
							
							PreviewState& state = BlockStyle::blockPreviewStates[blockStyleIndex];
							BoolType solid = state.IsSolid();
							if (!solid)
								preview.hasTransparent = true;

							preview.states[blockIndex] = { true, solid, state.IsWaterlogged(), (uint8_t)(skyLight + blockLight) };
							preview.hasBlocks = true;
						}
						else // Air
							preview.states[blockIndex] = { false, false, false, (uint8_t)(skyLight + blockLight) };
					}
				}
			}
		}
		catch (const QString& ex)
		{
			WARNING("Error reading section at " + NumStr(chunk->x) + ", " + NumStr(chunk->z) + " [" + NumStr(chunkIndex) + "]: " + ex);
			return false;
		}

		// Check builder palette
		if (dataType == BUILDER)
		{
			if (builder.palette.Size()) // Trim memory
				builder.palette.Trim();
			else // Add air
				AddBuilderState({ 0, 0, false });
		}

		return true;
	}

	Section::~Section()
	{
		// Free array data
		for (IntType i = 0; i < builder.renderModelMultipartIds.Size(); i++)
			builder.renderModelMultipartIds[i].vec.Clear();
	}

	void Section::ParseBlockPalettePreview(NbtCompound* nbt, StringType paletteName, StringType dataName, Chunk::Format format)
	{
		struct PreviewPaletteEntry
		{
			uint16_t styleIndex;
			BoolType waterlogged;
			uint8_t stateFlags = 0;
			uint8_t emission = 0;
			BoolType transparent = false;
		};
		FastVector<PreviewPaletteEntry> blockStylePalette;
		StringType propertiesName, idName;
		bool emptyNames = false;

		if (format >= Chunk::JAVA_26_3)
		{
			propertiesName = "properties";
			idName = "id";
			emptyNames = true;
		}
		else
		{
			propertiesName = "Properties";
			idName = "Name";
		}

		if (nbt->HasKey(paletteName))
		{
			auto parsePaletteEntry = [&](StringType id, NbtCompound* entry = nullptr)
			{
				id = id.Replaced("minecraft:", "");
				if (IsHistoricalGrassId(id, chunk->dataVersion) && !Preview::mcBlockIdStyleIndexMap.contains(id))
					id = "short_grass";
				if (id == "air") // Air blocks
				{
					blockStylePalette.Append({ 0, false });
					return;
				}

				// Check waterlogged status
				BoolType waterlogged = false;
				if (entry && entry->HasKey(propertiesName))
				{
					NbtCompound* props = entry->Compound(propertiesName);
					if (props->HasKey("waterlogged") && !World::waterRemoved) // Waterlogged status
						waterlogged = (props->String("waterlogged") == "true");
				}

				waterlogged = waterlogged || World::filteredMcBlockIdWaterloggedMap.value(id, false);
				if (waterlogged && Builder::mcBlockIdObjMap.contains(id) && !Builder::filteredMcBlockIdObjMap.contains(id))
					waterlogged = false;

				blockStylePalette.Append({ Preview::filteredMcBlockIdStyleIndexMap.value(id), waterlogged });
			};

			NbtTag* paletteTag = nbt->value.value(paletteName);
			if (paletteTag->type != TAG_LIST)
			{
				throw QString("Invalid section palette tag");
			}

			NbtType paletteType = ((NbtList*)paletteTag)->listType;
			if (paletteType != TAG_COMPOUND && paletteType != TAG_STRING)
			{
				throw QString("Invalid section palette list type");
			}

			blockStylePalette.Alloc(((NbtList*)paletteTag)->value.Size());

			// List of compounds
			if (paletteType == TAG_COMPOUND)
			{
				QVector<NbtCompound*> paletteComps = nbt->List<TAG_COMPOUND, NbtCompound>(paletteName);
				for (NbtCompound* entry : paletteComps)
				{
					if (entry->HasKey(idName))
						parsePaletteEntry(entry->String(idName), entry);
					else if (emptyNames && entry->HasKey(""))
						parsePaletteEntry(entry->String(""), entry);
					else
						throw QString("Missing section palette entry identifier");
				}
			}
			// List of strings
			else
			{
				QVector<NbtString*> paletteStrings = nbt->List<TAG_STRING, NbtString>(paletteName);
				for (NbtString* entry : paletteStrings)
					parsePaletteEntry(entry->value);
			}
		}

		// Resolve render flags once per palette entry, preserving each block's light below
		for (IntType p = 0; p < blockStylePalette.Size(); p++)
		{
			PreviewPaletteEntry& entry = blockStylePalette[p];
			BoolType solid = false;
			entry.transparent = entry.waterlogged;

			if (entry.styleIndex)
			{
				const PreviewState& state = BlockStyle::blockPreviewStates[entry.styleIndex];
				solid = state.IsSolid();
				entry.emission = state.GetLight();
				entry.transparent = !solid || (entry.waterlogged && !state.IsBlock());
			}

			entry.stateFlags = PreviewState(entry.styleIndex != 0, solid, entry.waterlogged, 0).value;
			preview.hasBlocks |= entry.styleIndex != 0 || entry.waterlogged;
		}

		if (nbt->HasKey(dataName) && nbt->LongArray(dataName).Size()) // Has array
		{
			preview.blockStyleIndices.Alloc(SECTION_SIZE3);
			const Heap<int64_t>& data = nbt->LongArray(dataName);
			if (!ForEachPaletteIndex(data.Data(), data.Size(), SECTION_SIZE3, blockStylePalette.Size(), 4,
				format >= Chunk::JAVA_1_16, [&](size_t b, uint16_t index) {
					const PreviewPaletteEntry& entry = blockStylePalette.Value(index);
					preview.blockStyleIndices[b] = entry.styleIndex;
					preview.hasTransparent |= entry.transparent;
					PreviewState& state = preview.states[b];
					state.value = entry.stateFlags | ComposePreviewLight(state.value, entry.emission);
				}))
				throw QString("Invalid section palette indices");
		}
		else if (blockStylePalette.Size() == 1) // Single block fills section
		{
			const PreviewPaletteEntry& entry = blockStylePalette.Value(0);
			const PreviewState& state = BlockStyle::blockPreviewStates[entry.styleIndex];

			preview.singleBlockStyle = BlockStyle::blockStyles[entry.styleIndex];
			preview.singleState = {
				state.IsBlock(),
				state.IsSolid(),
				entry.waterlogged,
				ComposePreviewLight(preview.states.Value(0).value, state.GetLight())
			};
			preview.hasTransparent = (!state.IsSolid() || (entry.waterlogged && !state.IsBlock()));

			if (!preview.hasLight || !KeepVaryingPreviewStates(preview.states.data, preview.states.Size(),
				preview.singleState.value, state.GetLight()))
				preview.states.FreeData();
		}
		else if (blockStylePalette.Size() > 1)
			throw QString("Missing section block indices");
		else
			preview.states.FreeData();
	}

	void Section::ParseBiomePalettePreview(NbtCompound* nbt, Chunk::Format format)
	{
		if (nbt->HasKey("biomes"))
		{
			NbtCompound* biomesRoot = nbt->Compound("biomes");

			// Parse biome palette
			FastVector<uint16_t> biomePalette;
			QVector<NbtString*> paletteStrings = biomesRoot->List<TAG_STRING, NbtString>("palette");

			biomePalette.Alloc(paletteStrings.size());
			for (NbtString* entry : paletteStrings)
				biomePalette.Append(Preview::mcBiomeIdIndexMap.value(entry->value.Replaced("minecraft:", "")));

			if (biomesRoot->HasKey("data") && biomesRoot->LongArray("data").Size()) // Has array
			{
				preview.biomeIndices.Alloc(64);
				ParsePaletteIndices(biomesRoot->LongArray("data"), preview.biomeIndices, biomePalette.Size(), format);
				
				for (IntType b = 0; b < preview.biomeIndices.Size(); b++) // From palette index to biome id
					preview.biomeIndices[b] = biomePalette[preview.biomeIndices.Value(b)];

			}
			else if (biomePalette.Size() == 1) // Single biome fills section
				preview.singleBiomeIndex = biomePalette[0];
			else if (biomePalette.Size() > 1)
				throw QString("Missing section biome indices");
		}
		else
			CopyLegacyBiomes(*this);
	}

	void Section::ParseBlockPaletteBuilder(NbtCompound* nbt, StringType paletteName, StringType dataName, Chunk::Format format)
	{
		QVector<BoolType> paletteHasTimeline;
		BoolType hasTimeline = false;
		StringType propertiesName, idName;
		bool emptyNames = false;
		
		if (format >= Chunk::JAVA_26_3)
		{
			propertiesName = "properties";
			idName = "id";
			emptyNames = true;
		}
		else
		{
			propertiesName = "Properties";
			idName = "Name";
		}

		// Convert NBT palette into builder palette
		if (nbt->HasKey(paletteName))
		{
			auto parsePaletteEntry = [&](StringType id, NbtCompound* entry = nullptr)
			{
				id = id.Replaced("minecraft:", "");
				if (IsHistoricalGrassId(id, chunk->dataVersion) && !Builder::mcBlockIdObjMap.contains(id))
					id = "short_grass";
				if (id != "air") // Non air
				{
					if (obj_block* block = Builder::mcBlockIdObjMap.value(id, nullptr))
					{
						BuilderState state = { (uint16_t)block->block_id, 0, World::mcBlockIdWaterloggedMap.value(id, false) };
						ArrType vars = Builder::mcBlockIdStateVarsMap.value(id, ArrType());

						if (entry && entry->HasKey(propertiesName)) // Parse properties
						{
							NbtCompound* propertiesComp = entry->Compound(propertiesName);
							QHashIterator<StringType, NbtTag*> propIt(propertiesComp->value);
							while (propIt.hasNext())
							{
								propIt.next();
								if (propIt.value()->type == NbtType::TAG_STRING) // Insert into vars
								{
									StringType name = propIt.key();
									StringType value = ((NbtString*)propIt.value())->value;
									
									IntType i = 0;
									for (i = 0; i < vars.Size(); i += 2)
										if (vars.Value(i) == name)
											break;
									
									vars[i] = name;
									vars[i + 1] = value;

									// Waterlogged status
									if (name == "waterlogged")
										state.waterlogged = (value == "true");
								}
							}
						}
						else
							state.waterlogged = block->waterlogged; // If block has "waterlogged: true"

						if (vars.Size()) // Array to id
							state.stateId = block_get_state_id(block->id, vars);

						builder.palette.Append(state);
						paletteHasTimeline.append(block->timeline);
						hasTimeline = hasTimeline || block->timeline;
						
						return;
					}
				}

				builder.palette.Append({ 0, 0, false });
				paletteHasTimeline.append(false);
			};

			NbtTag* paletteTag = nbt->value.value(paletteName);
			if (paletteTag->type != TAG_LIST)
			{
				throw QString("Invalid section palette tag");
			}

			NbtType paletteType = ((NbtList*)paletteTag)->listType;
			if (paletteType != TAG_COMPOUND && paletteType != TAG_STRING)
			{
				throw QString("Invalid section palette list type");
			}
			
			// List of compounds
			if (paletteType == TAG_COMPOUND)
			{
				QVector<NbtCompound*> paletteComps = nbt->List<TAG_COMPOUND, NbtCompound>(paletteName);
				
				builder.palette.Alloc(paletteComps.size());
				for (NbtCompound* entry : paletteComps)
				{
					if (entry->HasKey(idName))
						parsePaletteEntry(entry->String(idName), entry);
					else if (emptyNames && entry->HasKey(""))
						parsePaletteEntry(entry->String(""), entry);
					else
						throw QString("Missing section palette entry identifier");
				}
			}

			// List of strings
			else
			{
				QVector<NbtString*> paletteStrings = nbt->List<TAG_STRING, NbtString>(paletteName);
				
				builder.palette.Alloc(paletteStrings.size());
				for (NbtString* entry : paletteStrings)
					parsePaletteEntry(entry->value);
			}
		}

		if (nbt->HasKey(dataName) && nbt->LongArray(dataName).Size()) // Has array
		{
			if (builder.sizeTotal == SECTION_SIZE3) // Full section, read all indices
			{
				ParsePaletteIndices(nbt->LongArray(dataName), builder.paletteIndices, builder.palette.Size(), format, 4);

				// Count timelines
				if (hasTimeline)
					for (IntType b = 0; b < SECTION_SIZE3; b++)
						if (paletteHasTimeline.value(builder.paletteIndices.Value(b)))
							chunk->numTimelines++;
			}
			else // Convert
			{
				Heap<uint16_t> indices;
				indices.Alloc(SECTION_SIZE3);
				
				ParsePaletteIndices(nbt->LongArray(dataName), indices, builder.palette.Size(), format, 4);

				IntType b = 0;
				for (uint8_t y = blockStart.y; y < blockEnd.y; y++)
				for (uint8_t z = blockStart.z; z < blockEnd.z; z++)
				for (uint8_t x = blockStart.x; x < blockEnd.x; x++, b++) // ZYX order (Y and Z is flipped)
				{
					uint16_t blockIndex = y * SECTION_SIZE2 + z * SECTION_SIZE + x; // YZX order
					uint16_t paletteIndex = indices[blockIndex];
					builder.paletteIndices[b] = paletteIndex;

					// Count timelines
					if (hasTimeline && paletteHasTimeline.value(paletteIndex))
						chunk->numTimelines++;
				}
			}
		}
		else if (builder.palette.Size() > 1)
			throw QString("Missing section block indices");
	}

	void Section::GenerateFaces(Region::GenerateMode mode, const WorldVec& startPos, const WorldVec& endPos)
	{
		BoolType uniform = !preview.blockStyleIndices.Size();
		const BoolType uniformState = !preview.states.Size();
		IntType waterIndex = -1;

		// Match the array layout, visiting only boundary blocks for uniform sections
		for (uint8_t y = 0; y < SECTION_SIZE; y++)
		for (uint8_t z = startPos.z; z < endPos.z; z++)
		{
			uint8_t startX = startPos.x, stepX = 1;
			if (uniform && y > 0 && y < SECTION_SIZEM1 && z > 0 && z < SECTION_SIZEM1)
			{
				// Only the X boundary blocks can contribute faces on these rows
				if (startX > 0)
					startX = SECTION_SIZEM1;

				stepX = SECTION_SIZEM1;
			}

			for (uint8_t x = startX; x < endPos.x; x += stepX)
			{
				uint16_t blockIndex = y * SECTION_SIZE2 + z * SECTION_SIZE + x; // YZX order

				PreviewState state;
				if (uniformState)
					state = preview.singleState;
				else
					state = preview.states[blockIndex];

				// Skip ordinary air before looking up its style
				if (!state.IsBlock() && !state.IsWaterlogged())
					continue;

				BlockStyle* style;
				// Waterlogged air as water
				if (state.IsWaterlogged() && !state.IsBlock())
				{
					if (waterIndex < 0)
						waterIndex = Preview::filteredMcBlockIdStyleIndexMap.value("water", 0);

					++chunk->previewStyleLookupCount;
					style = BlockStyle::blockStyles.Value(waterIndex);
					state = BlockStyle::blockPreviewStates.Value(waterIndex);
				}
				else
				{
					if (uniform)
						style = preview.singleBlockStyle;
					else {
						++chunk->previewStyleLookupCount;
						style = BlockStyle::blockStyles.Value(preview.blockStyleIndices.Value(blockIndex));
					}

					if (preview.hideBedrock && style == BlockStyle::bedrockStyle)
						continue;
				}

				PreviewState states[Chunk::FaceDirectionAmount];
				if (!uniform && x > 0 && x < SECTION_SIZEM1 && y > 0 && y < SECTION_SIZEM1 && z > 0 && z < SECTION_SIZEM1)
				{
					// Interior blocks use direct offsets in the section array
					states[Chunk::RIGHT] = preview.states[blockIndex + 1];
					states[Chunk::LEFT] = preview.states[blockIndex - 1];
					states[Chunk::TOP] = preview.states[blockIndex + SECTION_SIZE2];
					states[Chunk::BOTTOM] = preview.states[blockIndex - SECTION_SIZE2];
					states[Chunk::FRONT] = preview.states[blockIndex + SECTION_SIZE];
					states[Chunk::BACK] = preview.states[blockIndex - SECTION_SIZE];
				}
				else
				{
					// Preserve region boundaries and uniform section lookup
					states[Chunk::RIGHT] = GetPreviewState({ x + 1, y, z }, mode);
					states[Chunk::LEFT] = GetPreviewState({ x - 1, y, z }, mode);
					states[Chunk::TOP] = GetPreviewState({ x, y + 1, z }, mode);
					states[Chunk::BOTTOM] = GetPreviewState({ x, y - 1, z }, mode);
					states[Chunk::FRONT] = GetPreviewState({ x, y, z + 1 }, mode);
					states[Chunk::BACK] = GetPreviewState({ x, y, z - 1 }, mode);
				}

				// Resolve visibility before biome and texture lookups
				BoolType solid = state.IsSolid();
				uint8_t directions = 0;
				for (uint8_t dir = 0; dir < Chunk::FaceDirectionAmount; dir++)
				{
					const PreviewState& dirState = states[dir];
					if (dirState.IsSolid()) // Skip colliding faces
						continue;

					if (!solid && ((dirState.IsBlock() && !dirState.IsSolid()) || dirState.IsWaterlogged())) // Merge transparent blocks
						continue;

					directions |= 1 << dir;
				}

				if (!directions)
					continue;

				uint16_t biomeIndex = 0;
				if (style->tint)
				{
					if (preview.biomeIndices.Size())
						biomeIndex = preview.biomeIndices.Value(BiomeSampleIndex(preview.biomeIndices.Size(), x, y, z));
					else
						biomeIndex = preview.singleBiomeIndex;
				}

				Region::MeshType meshType = (solid ? Region::DEFAULT : Region::TRANSPARENT);
				Chunk::Mesh& mesh = chunk->meshes[meshType];
				IntType faceDataIndex = y * chunk->faceDataSizeXZ + (z - startPos.z) * chunk->faceDataSizeX + (x - startPos.x);
				Chunk::FaceData& faceData = mesh.faceData[chunkIndex][faceDataIndex];
				mesh.faceDirections[chunkIndex] |= directions;

				for (uint8_t dir = 0; dir < Chunk::FaceDirectionAmount; dir++)
				{
					if (!(directions & (1 << dir)))
						continue;

					// Store block data of face
					uint16_t texPos = (dir == Chunk::FaceDirection::TOP ? style->topPos : style->sidePos) + biomeIndex;
					uint8_t light = std::max(state.GetLight(), blockFaceBaseLight[dir]) + std::min(states[dir].GetLight() * 2.5, 37.0);

					faceData.blockData[dir] = (texPos << 6) | light;
				}
			}
		}
	}

	void Section::GenerateFacesVisibility(Region::GenerateMode mode, const WorldVec& startPos, const WorldVec& endPos)
	{
		BoolType uniform = !preview.blockStyleIndices.Size();
		const BoolType uniformState = !preview.states.Size();
		IntType waterIndex = -1;

		// Match the array layout, visiting only boundary blocks for uniform sections
		for (uint8_t y = 0; y < SECTION_SIZE; y++)
		for (uint8_t z = startPos.z; z < endPos.z; z++)
		{
			uint8_t startX = startPos.x, stepX = 1;
			if (uniform && y > 0 && y < SECTION_SIZEM1 && z > 0 && z < SECTION_SIZEM1)
			{
				// Only the X boundary blocks can contribute faces on these rows
				if (startX > 0)
					startX = SECTION_SIZEM1;

				stepX = SECTION_SIZEM1;
			}

			for (uint8_t x = startX; x < endPos.x; x += stepX)
			{
				uint16_t blockIndex = y * SECTION_SIZE2 + z * SECTION_SIZE + x; // YZX order

				PreviewState state;
				if (uniformState)
					state = preview.singleState;
				else
					state = preview.states[blockIndex];

				// Skip ordinary air before looking up its style
				if (!state.IsBlock() && !state.IsWaterlogged())
					continue;

				BlockStyle* style = nullptr;
				const BoolType water = state.IsWaterlogged() && !state.IsBlock();
				if (water)
				{
					if (waterIndex < 0)
						waterIndex = Preview::filteredMcBlockIdStyleIndexMap.value("water", 0);
					state = BlockStyle::blockPreviewStates.Value(waterIndex);
				}
				else if (preview.hideBedrock)
				{
					if (uniform)
						style = preview.singleBlockStyle;
					else
					{
						++chunk->previewStyleLookupCount;
						style = BlockStyle::blockStyles.Value(preview.blockStyleIndices.Value(blockIndex));
					}
					if (style == BlockStyle::bedrockStyle)
						continue;
				}

				PreviewState states[Chunk::FaceDirectionAmount];
				if (!uniform && x > 0 && x < SECTION_SIZEM1 && y > 0 && y < SECTION_SIZEM1 && z > 0 && z < SECTION_SIZEM1)
				{
					// Interior blocks use direct offsets in the section array
					states[Chunk::RIGHT] = preview.states[blockIndex + 1];
					states[Chunk::LEFT] = preview.states[blockIndex - 1];
					states[Chunk::TOP] = preview.states[blockIndex + SECTION_SIZE2];
					states[Chunk::BOTTOM] = preview.states[blockIndex - SECTION_SIZE2];
					states[Chunk::FRONT] = preview.states[blockIndex + SECTION_SIZE];
					states[Chunk::BACK] = preview.states[blockIndex - SECTION_SIZE];
				}
				else
				{
					// Preserve region boundaries and uniform section lookup
					states[Chunk::RIGHT] = GetPreviewState({ x + 1, y, z }, mode);
					states[Chunk::LEFT] = GetPreviewState({ x - 1, y, z }, mode);
					states[Chunk::TOP] = GetPreviewState({ x, y + 1, z }, mode);
					states[Chunk::BOTTOM] = GetPreviewState({ x, y - 1, z }, mode);
					states[Chunk::FRONT] = GetPreviewState({ x, y, z + 1 }, mode);
					states[Chunk::BACK] = GetPreviewState({ x, y, z - 1 }, mode);
				}

				// Resolve visibility before biome and texture lookups
				BoolType solid = state.IsSolid();
				uint8_t directions = 0;
				for (uint8_t dir = 0; dir < Chunk::FaceDirectionAmount; dir++)
				{
					const PreviewState& dirState = states[dir];
					if (dirState.IsSolid()) // Skip colliding faces
						continue;

					if (!solid && ((dirState.IsBlock() && !dirState.IsSolid()) || dirState.IsWaterlogged())) // Merge transparent blocks
						continue;

					directions |= 1 << dir;
				}

				if (!directions)
					continue;

				if (!style)
				{
					if (water)
					{
						++chunk->previewStyleLookupCount;
						style = BlockStyle::blockStyles.Value(waterIndex);
					}
					else if (uniform)
						style = preview.singleBlockStyle;
					else
					{
						++chunk->previewStyleLookupCount;
						style = BlockStyle::blockStyles.Value(preview.blockStyleIndices.Value(blockIndex));
					}
				}

				uint16_t biomeIndex = 0;
				if (style->tint)
				{
					if (preview.biomeIndices.Size())
						biomeIndex = preview.biomeIndices.Value(BiomeSampleIndex(preview.biomeIndices.Size(), x, y, z));
					else
						biomeIndex = preview.singleBiomeIndex;
				}

				Region::MeshType meshType = (solid ? Region::DEFAULT : Region::TRANSPARENT);
				Chunk::Mesh& mesh = chunk->meshes[meshType];
				IntType faceDataIndex = y * chunk->faceDataSizeXZ + (z - startPos.z) * chunk->faceDataSizeX + (x - startPos.x);
				Chunk::FaceData& faceData = mesh.faceData[chunkIndex][faceDataIndex];
				mesh.faceDirections[chunkIndex] |= directions;

				for (uint8_t dir = 0; dir < Chunk::FaceDirectionAmount; dir++)
				{
					if (!(directions & (1 << dir)))
						continue;

					// Store block data of face
					uint16_t texPos = (dir == Chunk::FaceDirection::TOP ? style->topPos : style->sidePos) + biomeIndex;
					uint8_t light = std::max(state.GetLight(), blockFaceBaseLight[dir]) + std::min(states[dir].GetLight() * 2.5, 37.0);

					faceData.blockData[dir] = (texPos << 6) | light;
				}
			}
		}
	}

	void Section::GenerateFacesUniform(Region::GenerateMode mode, const WorldVec& startPos, const WorldVec& endPos)
	{
		const BlockStyle* style=preview.singleBlockStyle;
		if(preview.hideBedrock&&style==BlockStyle::bedrockStyle)return;
		const bool solid=preview.singleState.IsSolid();
		auto& mesh=chunk->meshes[solid?Region::DEFAULT:Region::TRANSPARENT];
		const bool varying=preview.states.Size()!=0;
		for(uint8_t y=0;y<SECTION_SIZE;++y)
		for(uint8_t z=startPos.z;z<endPos.z;++z)
		{
			uint8_t startX=startPos.x,stepX=1;
			if(y>0&&y<SECTION_SIZEM1&&z>0&&z<SECTION_SIZEM1)
			{
				if(startX>0)startX=SECTION_SIZEM1;
				stepX=SECTION_SIZEM1;
			}
			for(uint8_t x=startX;x<endPos.x;x+=stepX)
			{
				PreviewState states[Chunk::FaceDirectionAmount];
				uint8_t directions=0;
				auto check=[&](uint8_t dir,const WorldVec& pos) {
					const PreviewState adjacent=region->GetPreviewState(preview.regionPos+pos,mode);
					if(adjacent.IsSolid())return;
					if(!solid&&(adjacent.IsBlock()||adjacent.IsWaterlogged()))return;
					states[dir]=adjacent;
					directions|=1<<dir;
				};
				if(x==SECTION_SIZEM1)check(Chunk::RIGHT,{x+1,y,z});
				if(x==0)check(Chunk::LEFT,{x-1,y,z});
				if(y==SECTION_SIZEM1)check(Chunk::TOP,{x,y+1,z});
				if(y==0)check(Chunk::BOTTOM,{x,y-1,z});
				if(z==SECTION_SIZEM1)check(Chunk::FRONT,{x,y,z+1});
				if(z==0)check(Chunk::BACK,{x,y,z-1});
				if(!directions)continue;

				const uint16_t blockIndex=y*SECTION_SIZE2+z*SECTION_SIZE+x;
				const PreviewState state=varying?preview.states[blockIndex]:preview.singleState;
				uint16_t biomeIndex=0;
				if(style->tint)
					biomeIndex=preview.biomeIndices.Size()?
						preview.biomeIndices.Value(BiomeSampleIndex(preview.biomeIndices.Size(),x,y,z)):preview.singleBiomeIndex;
				const IntType faceDataIndex=y*chunk->faceDataSizeXZ+(z-startPos.z)*chunk->faceDataSizeX+(x-startPos.x);
				auto& faceData=mesh.faceData[chunkIndex][faceDataIndex];
				mesh.faceDirections[chunkIndex]|=directions;
				for(uint8_t dir=0;dir<Chunk::FaceDirectionAmount;++dir)
				{
					if(!(directions&(1<<dir)))continue;
					uint16_t texPos=(dir==Chunk::TOP?style->topPos:style->sidePos)+biomeIndex;
					uint8_t light=std::max(state.GetLight(),blockFaceBaseLight[dir])+std::min(states[dir].GetLight()*2.5,37.0);
					faceData.blockData[dir]=(texPos<<6)|light;
				}
			}
		}
	}

	void Section::ParsePaletteIndices(const Heap<int64_t>& dataArray, Heap<uint16_t>& paletteIndices, IntType paletteSize, Chunk::Format format, IntType minBits)
	{
		if (!DecodePaletteIndices(dataArray.Data(), dataArray.Size(), paletteIndices.data, paletteIndices.Size(),
			paletteSize, minBits, format >= Chunk::JAVA_1_16))
			throw QString("Invalid section palette indices");
	}

	PreviewState Section::GetPreviewState(const WorldVec& pos, Region::GenerateMode mode)
	{
		// Position is outside section, check in region (slower)
		if (pos.x < 0 || pos.x > SECTION_SIZEM1 ||
			pos.y < 0 || pos.y > SECTION_SIZEM1 ||
			pos.z < 0 || pos.z > SECTION_SIZEM1)
			return region->GetPreviewState(preview.regionPos + pos, mode);

		uint16_t blockIndex = pos.y * SECTION_SIZE2 + pos.z * SECTION_SIZE + pos.x; // YZX order
		if (preview.states.Size())
			return preview.states[blockIndex];
		else
			return preview.singleState;
	}

	void Section::InitBuilderData(const WorldVec& pos, const WorldVec& size)
	{
		dataType = BUILDER;

		// Convert Y up to Z up
		builder.pos = { pos.x, pos.z, pos.y };
		builder.size = { size.x, size.z, size.y };
		builder.sizeXY = builder.size.x * builder.size.y;
		builder.sizeTotal = builder.sizeXY * builder.size.z;

		builder.renderModelIds.Alloc(builder.sizeTotal); // Initialized with 0
		builder.paletteIndices.Alloc(builder.sizeTotal);
		builder.renderModelMultipartIds.Append(ArrType()); // Air
	}

	IntType Section::AddBuilderState(const BuilderState& state)
	{
		// Find existing block in palette
		int index;
		for (index = builder.palette.Size() - 1; index >= 0; index--)
		{
			const BuilderState& entry = builder.palette.Value(index);
			if (entry.blockId == state.blockId && entry.stateId == state.stateId && entry.waterlogged == state.waterlogged)
				break;
		}

		// Add new
		if (index < 0)
		{
			index = builder.palette.Size();
			builder.palette.Append(state);
		}

		return index;
	}

	IntType Section::GetBlockOffset(const WorldVec& pos)
	{
		IntType blockX = ((pos.x + Builder::offset.x) & SECTION_SIZEM1) - blockStart.x;
		IntType blockY = ((pos.y + Builder::offset.y) & SECTION_SIZEM1) - blockStart.z; // blockStart uses Y up
		IntType blockZ = ((pos.z + Builder::offset.z) & SECTION_SIZEM1) - blockStart.y;
		
		return blockZ * builder.sizeXY + blockY * builder.size.x + blockX;
	}

	BuilderState& Section::GetBuilderState(const WorldVec& pos)
	{
		static BuilderState emptyState = { 0, 0, false };
		if (!builder.palette.Size())
			return emptyState;

		if (builder.palette.Size() == 1)
			return builder.palette[0];

		IntType offset = GetBlockOffset(pos);
		return builder.palette[builder.paletteIndices[offset]];
	}

	int32_t& Section::GetRenderModel(const WorldVec& pos)
	{
		IntType offset = GetBlockOffset(pos);
		return builder.renderModelIds[offset];
	}

	Section* Builder::GetSection(const WorldVec& pos)
	{
		IntType sectionX, sectionY, sectionZ, sectionPos;
		sectionX = (pos.x + offset.x) >> 4;
		sectionY = (pos.y + offset.y) >> 4;
		sectionZ = (pos.z + offset.z) >> 4;
		sectionPos = sectionZ * Builder::sectionsXY + sectionY * Builder::sectionsNum.x + sectionX;

		return Builder::sections.Value(sectionPos);
	}
}
