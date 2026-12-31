#include "McpServer.hpp"
#include "KeyframeBatch.hpp"
#include "RigPackage.hpp"

#include "AppHandler.hpp"
#include "AppWindow.hpp"
#include "Diagnostics.hpp"
#include "Asset/DataStructure.hpp"
#include "Generated/Scripts.hpp"
#include "Animation/AnimationLayerRuntime.hpp"
#include "Animation/ChannelCurveRuntime.hpp"
#include "Animation/AnimationLayerService.hpp"
#include "Animation/PoseLibraryService.hpp"
#include "Animation/NativeTimelineEdit.hpp"
#include "ExportJob.hpp"
#include "World/World.hpp"
#include "World/WorldChunkLod.hpp"
#include "Render/RenderPassProfile.hpp"
#include "Render/MaterialGraphScene.hpp"
#include "Render/MaterialPresetLibrary.hpp"
#include "Render/Lut3D.hpp"
#include "Render/RenderScopes.hpp"
#include "Render/SelectiveColorGrade.hpp"
#include "Animation/AnimationClipTransition.hpp"
#include "Animation/MotionQuality.hpp"
#include "Animation/MotionLibrary.hpp"
#include "Animation/RigDynamics.hpp"
#include "Render/CameraContinuity.hpp"
#include "Render/PhysicalLighting.hpp"
#include "Render/HdrExrWriter.hpp"
#include "Render/ShaderIrCompiler.hpp"
#include "Mcp/ProductionManifest.hpp"
#include <QPainter>
#include <QDateTime>
#include "Render/GradePresetFile.hpp"
#include "Render/MaterialGraphEdit.hpp"
#include "Render/CameraLensService.hpp"
#include "Render/GraphicsApiHandler.hpp"
#include "Render/PrimitiveRenderer.hpp"
#include "Render/VertexBufferRenderer.hpp"
#include "Render/GLWidget.hpp"
#include "Asset/Surface.hpp"
#include "Library/AudioClipTiming.hpp"
#include "Library/AudioTrackMeter.hpp"
#include "Asset/Sound.hpp"
#include <QOpenGLContext>
#include <QOpenGLShader>

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QJsonDocument>
#include <QPixmap>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QTableWidget>
#include <QHeaderView>
#include <QFileDialog>
#include <QCryptographicHash>
#include <QLockFile>
#include <QMap>
#include <QScopedValueRollback>
#include <QUuid>

#include <array>
#include <cmath>
#include <limits>
#include <iostream>
#include <string>
#include <tuple>
#include <utility>

namespace CppProject
{
	namespace
	{
		constexpr int MaxConnections = 16;
		constexpr int MaxBatchSize = 32;
		constexpr int RenderMinSide = 64;
		constexpr int RenderMaxWidth = 3840;
		constexpr int RenderMaxHeight = 2160;
		constexpr int RenderMaxFps = 240;
		constexpr int RenderMaxSamples = 256;
		constexpr int RenderMaxPngCompression = 9;
		constexpr int RenderMaxFrames = 100000;
		constexpr int RenderMaxBitrate = 100000000;
		constexpr int RenderQueueMaxJobs = 64;
		constexpr int RequestTimeout = 10000;
		constexpr int BridgeTimeout = 300000;
		constexpr const char* TokenEnv = "MINEIMATOR_MCP_TOKEN";

		bool ValidConfiguredToken(const QByteArray& token)
		{
			return token.isEmpty() || McpHttp::ValidToken(std::string_view(token.constData(), size_t(token.size())));
		}

		int PoolSurfaceReferences(obj_render_surface_pool* pool, IntType match)
		{
			int surfaceCount = 0;
			auto count = [&](IntType handle) {
				return surface_exists(handle) && (match == null_ || handle == match) ? 1 : 0;
			};
			auto countArray = [&](ArrType& arr) {
				for (IntType i = 0; i < array_length(VarType::CreateRef(arr)); ++i)
					surfaceCount += count(arr.Value(i).ToInt());
			};
			for (IntType i = 0; i < array_length(VarType::CreateRef(pool->surface)); ++i)
				surfaceCount += count(pool->surface.Value(i).ToInt());
			countArray(idArr(pool->id, surface_hdr));
			countArray(idArr(pool->id, surface_hdr_post));
			countArray(idArr(pool->id, surface_blur));
			countArray(idArr(pool->id, surface_blur_temp));
			countArray(idArr(pool->id, surface_post));
			countArray(idArr(pool->id, surface_sun_buffer));
			for (const IntType handle : {
				pool->surface_specular_base.ToInt(), pool->surface_depth.ToInt(),
				pool->surface_depth_low.ToInt(), pool->surface_volume_front.ToInt(),
				pool->surface_volume_back.ToInt(), pool->surface_normal.ToInt(),
				pool->surface_material.ToInt(), pool->surface_diffuse.ToInt(), pool->surface_mask.ToInt(),
				pool->surface_shadows.ToInt(), pool->surface_specular.ToInt(), pool->surface_fog.ToInt(),
				pool->surface_sss.ToInt(), pool->surface_sss_range.ToInt(), pool->surface_glow.ToInt(),
				pool->surface_indirect_raydata.ToInt(), pool->surface_reflections_raydata.ToInt(),
				pool->surface_lens.ToInt(), pool->surface_samples.ToInt(), pool->surface_grain_noise.ToInt(),
				pool->surface_spot_buffer.ToInt(), pool->surface_point_buffer.ToInt(), pool->surface_point_atlas_buffer.ToInt()})
				surfaceCount += count(handle);

			return surfaceCount;
		}

		Surface* NativePreviewAtlas(obj_render_surface_pool* pool, IntType side)
		{
			auto* view = pool &&
				(pool->owner == global::_app->view_main || pool->owner == global::_app->view_second) ?
				ObjTypeOpt(obj_view, pool->owner.ToInt()) : nullptr;
			if (!view || view->show <= 0 || view->renderer != e_renderer_STANDARD ||
				pool->width != view->surface_width || pool->height != view->surface_height ||
				pool->shadow_cache == null_ || pool->shadow_cache_ready == null_ ||
				ds_map_size(pool->shadow_cache) || ds_map_size(pool->shadow_cache_ready))
				return nullptr;
			auto* atlas = FindSurface(pool->surface_point_atlas_buffer.ToInt());
			if (!atlas || !atlas->frameBuffer || side <= 0 ||
				atlas->size.width() != side * 3 || atlas->size.height() != side * 2 ||
				atlas->frameBuffer->format != surface_r32float || !atlas->frameBuffer->depthBuffer ||
				atlas->frameBuffer->depthOnly || atlas->frameBuffer->size != atlas->size ||
				!GFX || atlas->frameBuffer->fboContext != GFX->glContext ||
				!atlas->frameBuffer->glFboId || !atlas->frameBuffer->glColorTexId ||
				!atlas->frameBuffer->glDepthStencilRboId)
				return nullptr;
			return atlas;
		}

		void FreePreviewRenderPoolsRetainingNativeAtlas(ScopeAny self, IntType nativePointSide)
		{
			if (!GFX || QOpenGLContext::currentContext() != GFX->glContext)
			{
				render_free(self);
				return;
			}
			struct Saved
			{
				VarType owner, width, height;
				IntType atlas = null_;
			};
			std::array<Saved, 2> saved;
			std::size_t count = 0;
			render_surface_pool_save();
			for (IntType i = 0; i < ds_list_size(global::render_surface_pool_list); ++i)
			{
				auto* pool = ObjTypeOpt(obj_render_surface_pool,
					DsList(global::render_surface_pool_list).Value(i).ToInt());
				auto* atlas = NativePreviewAtlas(pool, nativePointSide);
				if (!atlas || atlas == GFX->surface || count == saved.size() ||
					pool->id == global::render_surface_pool_current ||
					pool->surface_point_atlas_buffer == global::render_surface_point_atlas_buffer)
					continue;
				auto handle = pool->surface_point_atlas_buffer.ToInt();
				bool unique = PoolSurfaceReferences(pool, handle) == 1 && global::render_pass_surf != handle;
				for (IntType k = 0; k < array_length(VarType::CreateRef(global::render_pass_surfs)); ++k)
					if (global::render_pass_surfs.ValueRef(k) == handle)
						unique = false;
				withAll (obj_view, global::_app->id)
					if (self->surface == handle || self->surface_gizmos == handle || self->surface_gizmos_temp == handle)
						unique = false;
				for (IntType j = 0; j < ds_list_size(global::render_surface_pool_list); ++j)
				{
					if (i == j)
						continue;
					auto* other = ObjTypeOpt(obj_render_surface_pool,
						DsList(global::render_surface_pool_list).Value(j).ToInt());
					if (!other)
						continue;
					if (PoolSurfaceReferences(other, handle) || other->owner == pool->owner)
						unique = false;
					if (other->shadow_cache != null_)
					{
						auto key = ds_map_find_first(other->shadow_cache);
						while (!is_undefined(key))
						{
							if (DsMap(other->shadow_cache).Value(key) == handle)
								unique = false;
							key = ds_map_find_next(other->shadow_cache, key);
						}
					}
				}
				if (!unique)
					continue;
				saved[count++] = {pool->owner, pool->width, pool->height, handle};
			}
			for (IntType i = 0; i < ds_list_size(global::render_surface_pool_list); ++i)
			{
				auto* pool = ObjTypeOpt(obj_render_surface_pool,
					DsList(global::render_surface_pool_list).Value(i).ToInt());
				if (!pool)
					continue;
				for (std::size_t j = 0; j < count; ++j)
					if (pool->surface_point_atlas_buffer == saved[j].atlas)
						pool->surface_point_atlas_buffer = null_;
			}
			auto release = qScopeGuard([&]() {
				for (auto& item : saved)
					if (item.atlas != null_ && surface_exists(item.atlas))
						surface_free(item.atlas);
			});
			render_free(self);
			for (std::size_t j = 0; j < count; ++j)
			{
				auto& item = saved[j];
				render_surface_pool_set(item.owner, item.width, item.height);
				global::render_surface_point_atlas_buffer = item.atlas;
				render_surface_pool_save();
				item.atlas = null_;
			}
			global::render_surface_pool_current = null_;
			render_surface_pool_clear();
			if (GFX)
				GFX->ResetTextureBindings();
		}

		struct PreviewGlScope
		{
			~PreviewGlScope() { Stop(); }

			bool Start()
			{
				if (!IS_OPENGL)
					return true;
				if (!GFX || !GFX->glContext || !GFX->glOffScreenSurface || !App || !PR || !VB)
					return false;
				auto* primitive = PrimitiveRenderer::GetShader();
				if (!primitive || !primitive->IsLoaded() || !WindowSurface(GFX->surface) ||
					PR->vertices.Size() || (VB->currentBatch && VB->currentBatch->numObjects))
					return false;

				windowBefore = App->currentWindow;
				surfaceBefore = GFX->surface;
				shaderBefore = GFX->shader;
				vaoBefore = GFX->glCurrentVboId;
				contextBefore = QOpenGLContext::currentContext();
				contextSurfaceBefore = contextBefore ? contextBefore->surface() : nullptr;
				if (contextBefore && !contextSurfaceBefore)
					return false;

				if (App->headless)
					target = App->headlessSurface;
				else
				{
					auto* window = App->mainWindow;
					if (!window || !window->glWidget || window->glWidget->context() != GFX->glContext)
						return false;
					target = window->GetSurface();
				}
				if (!target)
					return false;

				if (contextBefore == GFX->glContext)
				{
					GFX->glGetIntegerv(GL_CURRENT_PROGRAM, &program);
					GFX->glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
					GFX->glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
					GFX->glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
					GFX->glGetIntegerv(GL_VIEWPORT, viewport);
					GFX->glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
				}

				if (!App->headless)
					App->currentWindow = App->mainWindow;
				if (!GFX->StartOffScreenRender())
				{
					App->currentWindow = windowBefore;
					RestoreContext();
					return false;
				}
				acquired = true;

				GFX->surface = target;
				surfaceAttempted = true;
				if (!target->BeginUse(App->headless ? QSize() : AppWin->size()))
					return false;
				GFX->shader = primitive;
				shaderAttempted = true;
				return primitive->BeginUse();
			}

			void RestoreRenderTarget()
			{
				if (acquired && surfaceAttempted && GFX->surface && GFX->surface != target)
					surface_reset_target();
			}

			void Stop()
			{
				if (!acquired)
					return;
				RestoreRenderTarget();
				if (shaderAttempted && GFX->shader)
				{
					GFX->SubmitBatch();
					GFX->shader->EndUse();
				}
				if (surfaceAttempted)
				{
					GFX->ResetMRT();
					target->EndUse();
				}

				GFX->surface = surfaceBefore;
				GFX->shader = shaderBefore;
				GFX->glCurrentVboId = vaoBefore;
				App->currentWindow = windowBefore;
				GFX->ResetTextureBindings();

				RestoreContext();
				if (contextBefore == GFX->glContext && QOpenGLContext::currentContext() == contextBefore &&
					contextBefore->surface() == contextSurfaceBefore)
				{
					GFX->glUseProgram(program && GFX->glIsProgram(program) ? GLuint(program) : 0);
					GFX->glBindVertexArray(vao && GFX->glIsVertexArray(vao) ? GLuint(vao) : 0);
					GFX->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo && GFX->glIsFramebuffer(drawFbo) ? GLuint(drawFbo) : 0);
					GFX->glBindFramebuffer(GL_READ_FRAMEBUFFER, readFbo && GFX->glIsFramebuffer(readFbo) ? GLuint(readFbo) : 0);
					GFX->glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
					GFX->glActiveTexture(activeTexture);
				}
				acquired = false;
			}

		private:
			static bool WindowSurface(Surface* surface)
			{
				if (!surface || surface == App->headlessSurface)
					return true;
				for (auto* window : App->windows)
					if (window && window->glWidget &&
						(surface == window->glWidget->swapchain[0] || surface == window->glWidget->swapchain[1]))
						return true;
				return false;
			}

			void RestoreContext()
			{
				if (contextBefore && contextSurfaceBefore)
				{
					if (QOpenGLContext::currentContext() != contextBefore || contextBefore->surface() != contextSurfaceBefore)
						if (!contextBefore->makeCurrent(contextSurfaceBefore))
							WARNING("Could not restore preview OpenGL context");
				}
				else if (QOpenGLContext::currentContext() == GFX->glContext)
					GFX->glContext->doneCurrent();
			}

			AppWindow* windowBefore = nullptr;
			Surface* surfaceBefore = nullptr;
			Surface* target = nullptr;
			Shader* shaderBefore = nullptr;
			QOpenGLContext* contextBefore = nullptr;
			QSurface* contextSurfaceBefore = nullptr;
			GLuint vaoBefore = 0;
			GLint program = 0, vao = 0, drawFbo = 0, readFbo = 0, viewport[4] = {}, activeTexture = GL_TEXTURE0;
			bool acquired = false, surfaceAttempted = false, shaderAttempted = false;
		};

		struct RpcError
		{
			int code;
			QString message;
		};

		bool ValidId(const QJsonValue& id)
		{
			return id.isString() || (id.isDouble() && std::isfinite(id.toDouble()) &&
				std::floor(id.toDouble()) == id.toDouble());
		}

		bool ValidEnvelope(const QJsonObject& req)
		{
			QJsonValue id = req.value("id");
			return req["jsonrpc"].toString() == "2.0" && req["method"].isString() &&
				(id.isUndefined() || ValidId(id)) && !req.contains("result") && !req.contains("error");
		}

		bool BatchDuplicateIds(const QJsonArray& batch)
		{
			QJsonArray ids;
			for (const QJsonValue& value : batch)
			{
				QJsonObject obj = value.toObject();
				QJsonValue id = obj.value("id");
				if (!ValidEnvelope(obj) || !ValidId(id))
					continue;
				for (const QJsonValue& existing : ids)
					if (existing == id)
						return true;
				ids.append(id);
			}
			return false;
		}

		QJsonObject MakeRpcError(const QJsonValue& id, int code, const QString& message)
		{
			return QJsonObject{
				{"jsonrpc", "2.0"}, {"id", ValidId(id) ? id : QJsonValue(QJsonValue::Null)},
				{"error", QJsonObject{{"code", code}, {"message", message}}}
			};
		}

		QJsonObject MakeTextResult(const QString& text, bool isError = false)
		{
			QJsonObject item;
			item["type"] = "text";
			item["text"] = text;
			QJsonArray content;
			content.append(item);
			QJsonObject res;
			res["content"] = content;
			if (isError)
				res["isError"] = true;
			return res;
		}

		QJsonObject MakeJsonResult(const QJsonValue& val, bool isError = false)
		{
			QJsonDocument doc = val.isArray() ? QJsonDocument(val.toArray()) : QJsonDocument(val.toObject());
			return MakeTextResult(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)), isError);
		}

		QJsonObject SerializeExportStatus()
		{
			QJsonObject status;
			status["state"] = lastExport.State();
			if (!lastExport.id)
				return status;
			status["job_id"] = QString::number(qulonglong(lastExport.id));
			status["type"] = QString::fromStdString(lastExport.type);
			status["output_path"] = QString::fromStdString(lastExport.path);
			if (lastExport.mcpStarted && lastExport.type == "image_sequence")
			{
				status["output_directory"] = QString::fromStdString(lastExport.path);
				status["filename_pattern"] = QString("frame_%0") + QString::number(QString::number(qulonglong(lastExport.total)).size()) + "d.png";
				if (lastExport.pngCompression >= 0)
					status["png_compression"] = lastExport.pngCompression;
				if (lastExport.resumeExisting)
				{
					status["resume_existing"] = true;
					status["skipped_frames"] = qint64(lastExport.skippedFrames);
				}
			}
			status["frames_done"] = qint64(lastExport.frames);
			status["total_frames"] = qint64(lastExport.total);
			status["success"] = lastExport.phase == ExportPhase::Succeeded;
			status["terminal"] = !lastExport.Active();
			status["cancel_available"] = lastExport.mcpStarted && lastExport.Active() && global::_app &&
				global::_app->window_state.QStr() == "export_movie";
			const uint64_t remaining = lastExport.total > lastExport.frames ? lastExport.total - lastExport.frames : 0;
			status["progress"] = QJsonObject{{"frames_remaining", qint64(remaining)},
				{"frame_fraction", lastExport.total ? QJsonValue(double(lastExport.total - remaining) / double(lastExport.total)) : QJsonValue(QJsonValue::Null)},
				{"render_iterations_done", QString::number(qulonglong(lastExport.renderIterations))},
				{"current_frame_iterations", QString::number(qulonglong(lastExport.currentFrameIterations))},
				{"last_frame_iterations", lastExport.frames ? QJsonValue(QString::number(qulonglong(lastExport.lastFrameIterations))) : QJsonValue(QJsonValue::Null)}};
			if (lastExport.plan)
			{
				const ExportPlan& p = *lastExport.plan;
				QJsonObject plan{{"start_frame", p.startFrame}, {"end_frame", p.endFrame}, {"project_tempo", p.tempo},
					{"fps", p.fps}, {"width", qint64(p.width)}, {"height", qint64(p.height)},
					{"renderer", QString::fromStdString(p.renderer)}, {"include_audio", p.includeAudio},
					{"remove_background", p.removeBackground}, {"watermark", p.watermark}};
				if (p.bitrate)
					plan["bitrate"] = qint64(*p.bitrate);
				if (lastExport.type == "image_sequence")
					plan["png_compression"] = p.pngCompression ? QJsonValue(*p.pngCompression) : QJsonValue(QJsonValue::Null);
				status["plan"] = plan;
			}
			if (lastExport.sampleOverride)
			{
				status["samples_override"] = lastExport.sampleOverride;
				status["last_frame_samples"] = lastExport.lastFrameSamples;
				status["completed_samples"] = qint64(lastExport.completedSamples);
			}
			if (lastExport.cancelRequested)
				status["cancel_requested"] = true;
			if (!lastExport.cameraSaveId.empty())
				status["camera_save_id"] = QString::fromStdString(lastExport.cameraSaveId);
			if (!lastExport.error.empty())
			{
				status["error"] = QString::fromStdString(lastExport.error);
				status["error_code"] = qint64(lastExport.errorCode);
			}
			return status;
		}

		QJsonObject MakeProp(const QString& type, const QString& desc)
		{
			QJsonObject o;
			o["type"] = type;
			o["description"] = desc;
			return o;
		}

		QJsonObject MakeArrayProp(const QString& itemType, const QString& desc, int count = 0)
		{
			QJsonObject prop = MakeProp("array", desc);
			prop["items"] = QJsonObject{{"type", itemType}};
			if (count > 0)
			{
				prop["minItems"] = count;
				prop["maxItems"] = count;
			}
			return prop;
		}

		void AddKeyframePageProps(QJsonObject& props)
		{
			QJsonObject offset = MakeProp("integer", "Skip keyframes in native timeline order (enables pagination)");
			offset["minimum"] = 0;
			offset["maximum"] = std::numeric_limits<int>::max();
			props["keyframe_offset"] = offset;
			QJsonObject limit = MakeProp("integer", "Maximum keyframes to return; pagination defaults to 128 when only offset is specified");
			limit["minimum"] = 1;
			limit["maximum"] = 256;
			props["keyframe_limit"] = limit;
		}


		void AddNativeCueProps(QJsonObject& p)
		{
			p["start_marker_save_id"] = MakeProp("string", "Optional authored cue start, paired with end_marker_save_id");
			p["end_marker_save_id"] = MakeProp("string", "Exclusive authored cue end; use the marker save_id");
			p["use_timeline_region"] = MakeProp("boolean", "Use the editor's selected timeline range instead of frame or marker bounds");
		}

		struct NativeCueRange
		{
			double start = 0, end = 0;
			bool frameBounds = false, markerBounds = false, regionBounds = false;
			QJsonValue region{QJsonValue::Null};
			QJsonObject markers;
			bool named() const { return markerBounds || regionBounds; }
		};

		QString ResolveNativeCueRange(const QJsonObject& args, NativeCueRange& range)
		{
			auto* app = global::_app;
			range.start = args["start_frame"].toDouble(0);
			range.end = args["end_frame"].toDouble(app->timeline_length.ToReal());
			range.frameBounds = args.contains("start_frame") || args.contains("end_frame");
			range.markerBounds = args.contains("start_marker_save_id") || args.contains("end_marker_save_id");
			if (args.contains("use_timeline_region") && !args["use_timeline_region"].isBool())
				return "use_timeline_region must be boolean.";
			range.regionBounds = args["use_timeline_region"].toBool();
			if (int(range.frameBounds) + int(range.markerBounds) + int(range.regionBounds) > 1)
				return "Choose frame bounds, marker bounds or the timeline region.";
			const double regionStart = app->timeline_region_start.ToReal(), regionEnd = app->timeline_region_end.ToReal();
			if (app->timeline_region_start != null_ && app->timeline_region_end != null_ &&
				std::isfinite(regionStart) && std::isfinite(regionEnd) && regionStart >= 0 && regionEnd > regionStart)
				range.region = QJsonObject{{"start_frame", regionStart}, {"end_frame", regionEnd}};
			if (range.markerBounds)
			{
				auto findMarker = [&](const char* key) -> obj_marker* {
					if (!args[key].isString() || args[key].toString().isEmpty() || args[key].toString().size() > 256)
						return nullptr;
					const VarType found = save_id_find(StringType(args[key].toString()));
					return found == null_ ? nullptr : ObjTypeOpt(obj_marker, found.ToInt());
				};
				obj_marker* first = findMarker("start_marker_save_id");
				obj_marker* last = findMarker("end_marker_save_id");
				if (!first || !last)
					return "Provide two existing native cue marker save_ids.";
				range.start = first->pos.ToReal();
				range.end = last->pos.ToReal();
				auto cue = [](obj_marker* marker) {
					return QJsonObject{{"marker_save_id", marker->save_id.ToStr().QStr()},
						{"name", marker->name.ToStr().QStr()}, {"frame", marker->pos.ToReal()}};
				};
				range.markers = QJsonObject{{"start", cue(first)}, {"end", cue(last)}};
			}
			else if (range.regionBounds)
			{
				if (range.region.isNull())
					return "No native timeline region is selected.";
				range.start = regionStart;
				range.end = regionEnd;
			}
			if (range.named() && (!std::isfinite(range.start) || !std::isfinite(range.end) || range.start < 0 || range.end <= range.start))
				return "Range end must be greater than its nonnegative start.";
			return {};
		}

		QJsonObject MakeToolDef(const QString& name, const QString& desc, const QJsonObject& props, const QStringList& required = {})
		{
			QJsonObject schema;
			schema["type"] = "object";
			schema["properties"] = props;
			if (!required.isEmpty())
			{
				QJsonArray req;
				for (const QString& r : required)
					req.append(r);
				schema["required"] = req;
			}
			QJsonObject tool;
			tool["name"] = name;
			tool["description"] = desc;
			tool["inputSchema"] = schema;
			return tool;
		}

		// Parse "#RRGGBB" or integer BGR color into GameMaker BGR int
		IntType ParseColorValue(const QJsonValue& v, IntType fallback = 0xFFFFFF)
		{
			if (v.isString())
			{
				QString s = v.toString().trimmed();
				if (s.startsWith("#"))
					s = s.mid(1);
				if (s.size() == 6)
				{
					bool ok = false;
					uint rgb = s.toUInt(&ok, 16);
					if (ok)
					{
						int r = (rgb >> 16) & 0xFF;
						int g = (rgb >> 8) & 0xFF;
						int b = rgb & 0xFF;
						return (b << 16) | (g << 8) | r;
					}
				}
			}
			if (v.isDouble())
				return IntType(v.toDouble());
			return fallback;
		}

		QString ColorToHex(IntType bgr)
		{
			int r = bgr & 0xFF;
			int g = (bgr >> 8) & 0xFF;
			int b = (bgr >> 16) & 0xFF;
			return QString("#%1%2%3")
				.arg(r, 2, 16, QChar('0'))
				.arg(g, 2, 16, QChar('0'))
				.arg(b, 2, 16, QChar('0'))
				.toUpper();
		}

		obj_timeline* FindTimelineByArg(const QJsonObject& args, const QString& keySaveId = "save_id", const QString& keyName = "name")
		{
			QString sid;
			if (args.contains(keySaveId) && args[keySaveId].isString())
				sid = args[keySaveId].toString();
			else if (args.contains("id") && args["id"].isString())
				sid = args["id"].toString();

			if (args.contains(keySaveId) || (args.contains("id") && args["id"].isString()))
			{
				VarType found = save_id_find(StringType(sid));
				return found != null_ ? ObjTypeOpt(obj_timeline, found.ToInt()) : nullptr;
			}
			if (args.contains("id") && args["id"].isDouble())
			{
				double id = args["id"].toDouble();
				if (id < 0 || id >= 9007199254740992.0 || std::floor(id) != id)
					return nullptr;
				return ObjTypeOpt(obj_timeline, IntType(id));
			}
			if (args.contains(keyName) && args[keyName].isString())
			{
				QString target = args[keyName].toString();
				obj_timeline* match = nullptr;
				List* list = FindList(global::_app->project_timeline_list);
				if (list)
				{
					for (IntType i = 0; i < list->vec.size(); i++)
					{
						obj_timeline* tl = ObjTypeOpt(obj_timeline, list->vec[i].value.ToInt());
						if (!tl)
							continue;
						if (tl->display_name.ToStr().QStr().compare(target, Qt::CaseInsensitive) == 0 ||
							tl->name.ToStr().QStr().compare(target, Qt::CaseInsensitive) == 0)
						{
							if (match)
								return nullptr;
							match = tl;
						}
					}
				}
				return match;
			}
			return nullptr;
		}

		obj_timeline* FindCameraByArg(const QJsonObject& args)
		{
			obj_timeline* cam = nullptr;
			if (args.contains("camera_save_id") || args.contains("camera_name"))
				cam = FindTimelineByArg(args, "camera_save_id", "camera_name");
			else if (args.contains("save_id") || args.contains("name") || args.contains("id"))
				cam = FindTimelineByArg(args);
			else
			{
				cam = ObjTypeOpt(obj_timeline, global::_app->timeline_camera.ToInt());
				if (!cam || cam->type != e_tl_type_CAMERA)
				{
					if (List* tls = FindList(global::_app->project_timeline_list))
					{
						for (IntType i = 0; i < tls->vec.size(); i++)
						{
							obj_timeline* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt());
							if (tl && tl->type == e_tl_type_CAMERA)
								return tl;
						}
					}
				}
			}
			return cam && cam->type == e_tl_type_CAMERA ? cam : nullptr;
		}

		QSet<IntType> TimelineIds()
		{
			QSet<IntType> ids;
			if (List* tls = FindList(global::_app->project_timeline_list))
				for (IntType i = 0; i < tls->vec.size(); i++)
					ids.insert(tls->vec[i].value.ToInt());
			return ids;
		}

		IntType FindListIndexCI(IntType listId, const QString& name)
		{
			List* list = FindList(listId);
			if (!list)
				return -1;
			for (IntType i = 0; i < list->vec.size(); i++)
			{
				if (list->vec[i].value.ToStr().QStr().compare(name, Qt::CaseInsensitive) == 0)
					return i;
			}
			return -1;
		}

		bool IsAssetsReady()
		{
			if (!global::_app || global::mc_res == null_)
				return false;
			if (global::_app->window_state.QStr() == "load_assets")
				return false;
			if (global::_app->bench_settings == null_)
				return false;
			obj_resource* mcRes = ObjTypeOpt(obj_resource, global::mc_res.ToInt());
			return mcRes != nullptr && bool(mcRes->ready);
		}

		void ComputeLookAtAngles(double cx, double cy, double cz, double tx, double ty, double tz, double& outRx, double& outRz)
		{
			constexpr double RadToDeg = 180.0 / 3.14159265358979323846;
			double dx = tx - cx;
			double dy = ty - cy;
			double dz = tz - cz;
			double horiz = std::hypot(dx, dy);
			outRz = std::atan2(dx, dy) * RadToDeg;
			outRx = -std::atan2(dz, horiz) * RadToDeg;
		}

		void CollectChildrenRecursive(obj_timeline* parent, QJsonArray& out)
		{
			List* tree = FindList(parent->tree_list);
			if (!tree)
				return;
			for (IntType i = 0; i < tree->vec.size(); i++)
			{
				obj_timeline* child = ObjTypeOpt(obj_timeline, tree->vec[i].value.ToInt());
				if (!child)
					continue;
				QJsonObject co;
				co["id"] = qint64(child->id);
				co["save_id"] = child->save_id.ToStr().QStr();
				co["name"] = child->display_name.ToStr().QStr();
				co["type"] = child->type_name.ToStr().QStr();
				co["parent_save_id"] = parent->save_id.ToStr().QStr();
				out.append(co);
				CollectChildrenRecursive(child, out);
			}
		}

		IntType ImportResourceFile(const QString& filePath, IntType resType)
		{
			if (filePath.isEmpty() || !QFileInfo::exists(filePath))
				return null_;
			IntType resId = new_res(ScopeAny(global::_app->id), StringType(filePath), resType);
			if (obj_resource* res = ObjTypeOpt(obj_resource, resId))
			{
				res->loaded = true;
				res_load(ScopeAny(resId));
			}
			return resId;
		}

		QJsonObject SerializeTimelineIdentity(obj_timeline* tl)
		{
			QJsonObject o;
			o["id"] = qint64(tl->id);
			o["save_id"] = tl->save_id.ToStr().QStr();
			o["name"] = tl->display_name.ToStr().QStr();
			o["type"] = tl->type_name.ToStr().QStr();
			o["type_id"] = qint64(tl->type.ToInt());
			if (tl->parent != global::_app->id)
			{
				if (obj_timeline* p = ObjTypeOpt(obj_timeline, tl->parent.ToInt()))
					o["parent_save_id"] = p->save_id.ToStr().QStr();
			}
			o["selected"] = bool(tl->selected);
			o["hide"] = bool(tl->hide);
			o["lock"] = bool(tl->lock);
			o["ghost"] = bool(tl->ghost);
			return o;
		}

		QJsonObject SerializeTimelineSummary(obj_timeline* tl)
		{
			QJsonObject o = SerializeTimelineIdentity(tl);
			o["planar_mirror"] = bool(tl->planar_mirror);
			o["smoke_sim_enabled"] = bool(tl->smoke_sim_enabled);

			QJsonArray pos;
			pos.append(tl->world_pos.Value(X_).ToReal());
			pos.append(tl->world_pos.Value(Y_).ToReal());
			pos.append(tl->world_pos.Value(Z_).ToReal());
			o["world_pos"] = pos;

			if (List* kfs = FindList(tl->keyframe_list))
				o["keyframe_count"] = qint64(kfs->vec.size());
			return o;
		}

		bool JsonToGmlVar(IntType vid, const QJsonValue& jv, VarType& value)
		{
			if (vid == e_value_CHANNEL_CURVES)
				return false;
			if (tl_value_is_string(vid) || vid == e_value_ITEM_NAME)
			{
				if (!jv.isString())
					return false;
				if (vid == e_value_MODIFIER_AUDIO_MODE && jv.toString() != "overall" && jv.toString() != "frequency")
					return false;
				if (vid == e_value_MODIFIER_AUDIO_RESPONSE_MODE && jv.toString() != "pulse" && jv.toString() != "sway")
					return false;
				value = StringType(jv.toString());
				return true;
			}
			if (tl_value_is_obj(vid) || vid == e_value_BEND_IK_TARGET)
			{
				if (jv.isNull() || (jv.isString() && jv.toString().isEmpty()))
				{
					value = null_;
					return true;
				}
				if (!jv.isString())
					return false;
				if (jv.toString() == "none")
				{
					value = tl_value_is_texture(vid) ? IntType(0) : null_;
					return true;
				}
				value = save_id_find(StringType(jv.toString()));
				if (value == null_)
					return false;
				if (vid == e_value_MODIFIER_AUDIO_SOURCE)
					return audio_reactive_source_valid(value);
				if (tl_value_is_texture(vid) && (value == project_pack_res || value == particle_sheet))
					return true;
				if (tl_value_is_texture(vid) || vid == e_value_TEXT_FONT || vid == e_value_SOUND_OBJ)
				{
					obj_resource* res = ObjTypeOpt(obj_resource, value.ToInt());
					return res && (vid != e_value_TEXT_FONT || res->type == e_res_type_FONT) &&
						(vid != e_value_SOUND_OBJ || res->type == e_res_type_SOUND);
				}
				obj_timeline* target = ObjTypeOpt(obj_timeline, value.ToInt());
				return target && ((vid != e_value_PATH_OBJ && vid != e_value_FOG_DENSITY_PATH) || target->type == e_tl_type_PATH);
			}
			if (tl_value_is_color(vid))
			{
				if (jv.isDouble() && (jv.toDouble() < 0 || jv.toDouble() > 0xFFFFFF || std::floor(jv.toDouble()) != jv.toDouble()))
					return false;
				IntType color = ParseColorValue(jv, -1);
				if (color < 0)
					return false;
				value = color;
				return true;
			}
			if (jv.isBool())
			{
				value = BoolType(jv.toBool());
				return true;
			}
			if (jv.isDouble())
			{
				double number = jv.toDouble();
				if (vid == e_value_IK_BLEND || vid == e_value_BEND_IK_INFLUENCE)
					number = std::clamp(number, 0.0, 1.0);
				value = RealType(number);
				return true;
			}
			return false;
		}

		constexpr std::array<IntType, 14> ClipChannels = {
			e_value_POS_X, e_value_POS_Y, e_value_POS_Z, e_value_ROT_X, e_value_ROT_Y, e_value_ROT_Z,
			e_value_SCA_X, e_value_SCA_Y, e_value_SCA_Z, e_value_TRANSITION,
			e_value_EASE_IN_X, e_value_EASE_IN_Y, e_value_EASE_OUT_X, e_value_EASE_OUT_Y
		};

		QString ClipChannelName(IntType channel)
		{
			return DsList(global::value_name_list).Value(channel).ToStr().QStr();
		}

		bool ClipChannelValue(IntType channel, const QJsonValue& json, VarType& value)
		{
			if (channel == e_value_TRANSITION)
			{
				if (!json.isString() || ds_list_find_index(global::transition_list, StringType(json.toString())) < 0)
					return false;
			}
			else if (!json.isDouble() || !std::isfinite(json.toDouble()) ||
				((channel == e_value_EASE_IN_X || channel == e_value_EASE_OUT_X) &&
				 (json.toDouble() < 0 || json.toDouble() > 1)))
				return false;
			return JsonToGmlVar(channel, json, value);
		}

		bool ClipTimelineSupported(const obj_timeline* tl)
		{
			return tl && tl->value_type.IntValue(e_value_type_TRANSFORM_POS) > 0 &&
				tl->value_type.IntValue(e_value_type_TRANSFORM_ROT) > 0 &&
				tl->value_type.IntValue(e_value_type_TRANSFORM_SCA) > 0;
		}

		bool ClipEditorIdle()
		{
			return global::frame_inline_target == null_ && global::_app->window_state == "" &&
				global::_app->window_busy == "" && !global::_app->timeline_playing &&
				!global::history_undo && !global::history_redo;
		}


		using NativeTimelineEdit::FindKeyframe;

		QJsonObject SerializeKeyframeCurve(obj_keyframe* kf)
		{
			const VarType& value = kf->value;
			return QJsonObject{
				{"transition", value.Value(e_value_TRANSITION).ToStr().QStr()},
				{"ease_in", QJsonArray{value.Value(e_value_EASE_IN_X).ToReal(), value.Value(e_value_EASE_IN_Y).ToReal()}},
				{"ease_out", QJsonArray{value.Value(e_value_EASE_OUT_X).ToReal(), value.Value(e_value_EASE_OUT_Y).ToReal()}}
			};
		}

		using NativeTimelineEdit::ReadFrame;
		using NativeTimelineEdit::IsNumericPoint;
		using NativeTimelineEdit::PrepareTimelineEdit;
		using NativeTimelineEdit::EnsureKeyframe;
		using NativeTimelineEdit::ApplyTimelineEdits;

		QJsonObject SerializeValues(const VarType& values, const ArrType& defaults)
		{
			QJsonObject out;
			if (List* names = FindList(global::value_name_list))
			{
				for (IntType vid = 0; vid < names->vec.size() && vid < values.Arr().Size(); vid++)
				{
					if (vid == e_value_CHANNEL_CURVES)
						continue;
					VarType v = values.Value(vid);
					if (vid < defaults.Size() && v == defaults.Value(vid))
						continue;
					QString key = names->vec[vid].value.ToStr().QStr();
					if (tl_value_is_obj(vid) || vid == e_value_BEND_IK_TARGET)
					{
						if (tl_value_is_texture(vid) && v == IntType(0))
							out[key] = "none";
						else if (v == null_)
							out[key] = QJsonValue(QJsonValue::Null);
						else if (v == project_pack_res)
							out[key] = "default";
						else
							out[key] = save_id_get(v).ToStr().QStr();
					}
					else if (v.IsString())
						out[key] = v.ToStr().QStr();
					else if (v.IsBool())
						out[key] = bool(v);
					else if (v.IsReal() || v.IsInt())
						out[key] = v.ToReal();
				}
			}
			return out;
		}
	}

	McpServer::~McpServer()
	{
		if (renderQueueDialog)
			delete renderQueueDialog.data();
		Stop();
	}

	bool McpServer::Start(quint16 port)
	{
		Stop();
		authToken = qgetenv(TokenEnv);
		if (!ValidConfiguredToken(authToken))
		{
			Diagnostics::LogInfo("MINEIMATOR_MCP_TOKEN is not a valid bearer token");
			return false;
		}
		listenPort = port;
		server = new QTcpServer();
		QObject::connect(server, &QTcpServer::newConnection, [this]() { OnNewConnection(); });
		if (!server->listen(QHostAddress::LocalHost, listenPort))
		{
			DEBUG("MCP server failed to listen on 127.0.0.1:" + QString::number(listenPort) + " - " + server->errorString());
			delete server;
			server = nullptr;
			return false;
		}
		listenPort = server->serverPort();
		Diagnostics::LogInfo(QString("MCP server listening on http://127.0.0.1:%1/mcp").arg(listenPort));
		return true;
	}

	void McpServer::Stop()
	{
		if (!server)
			return;
		server->close();
		const auto sockets = buffers.keys();
		buffers.clear();
		for (QTcpSocket* socket : sockets)
		{
			QObject::disconnect(socket, nullptr, nullptr, nullptr);
			socket->abort();
		}
		delete server;
		server = nullptr;
	}

	void McpServer::OnNewConnection()
	{
		while (server && server->hasPendingConnections())
		{
			QTcpSocket* socket = server->nextPendingConnection();
			if (!socket)
				continue;
			if (buffers.size() >= MaxConnections)
			{
				socket->abort();
				socket->deleteLater();
				continue;
			}
			socket->setReadBufferSize(McpHttp::MaxHeaderBytes + McpHttp::MaxBodyBytes + 1);
			Connection connection;
			connection.timeout = new QTimer(socket);
			connection.timeout->setSingleShot(true);
			QObject::connect(connection.timeout, &QTimer::timeout, socket, &QTcpSocket::abort);
			connection.timeout->start(RequestTimeout);
			buffers.insert(socket, connection);
			QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() { OnSocketReadyRead(socket); });
			QObject::connect(socket, &QTcpSocket::disconnected, socket, [this, socket]() {
				buffers.remove(socket);
				socket->deleteLater();
			});
			if (socket->bytesAvailable())
				OnSocketReadyRead(socket);
		}
	}

	void McpServer::OnSocketReadyRead(QTcpSocket* socket)
	{
		auto it = buffers.find(socket);
		if (it == buffers.end() || it->handled)
			return;
		Connection& connection = it.value();
		int status = 413;
		constexpr size_t maxSize = McpHttp::MaxHeaderBytes + McpHttp::MaxBodyBytes;
		if (socket->bytesAvailable() <= qint64(maxSize - size_t(connection.buffer.size())))
		{
			connection.buffer.append(socket->readAll());
			status = McpHttp::ParseRequest(
				std::string_view(connection.buffer.constData(), size_t(connection.buffer.size())),
				listenPort, connection.request,
				std::string_view(authToken.constData(), size_t(authToken.size())));
		}
		if (!status)
			return;

		connection.handled = true;
		connection.timeout->stop();
		if (status != 200)
		{
			connection.buffer.clear();
			const char* message = "Bad Request";
			switch (status)
			{
			case 401: message = "Unauthorized"; break;
			case 403: message = "Forbidden"; break;
			case 411: message = "Length Required"; break;
			case 413: message = "Payload Too Large"; break;
			case 415: message = "Unsupported Media Type"; break;
			case 417: message = "Expectation Failed"; break;
			case 431: message = "Request Header Fields Too Large"; break;
			}
			SendHttpResponse(socket, status, message, "text/plain", message);
			return;
		}

		QByteArray method = QByteArray::fromStdString(connection.request.method);
		QByteArray path = QByteArray::fromStdString(connection.request.path);
		QByteArray body = connection.buffer.mid(int(connection.request.bodyOffset), int(connection.request.bodyLength));
		connection.buffer.clear();
		HandleHttpRequest(socket, method, path, body);
	}

	void McpServer::SendHttpResponse(QPointer<QTcpSocket> socket, int statusCode, const QByteArray& statusText, const QByteArray& contentType, const QByteArray& body)
	{
		if (!socket || socket->state() != QAbstractSocket::ConnectedState)
			return;
		QByteArray resp;
		resp += "HTTP/1.1 " + QByteArray::number(statusCode) + " " + statusText + "\r\n";
		resp += "Content-Type: " + contentType + "\r\n";
		if (statusCode != 204)
			resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
		if (statusCode == 405)
			resp += "Allow: POST\r\n";
		if (statusCode == 401)
			resp += "WWW-Authenticate: Bearer realm=\"mineimator\"\r\n";
		resp += "Connection: close\r\n\r\n";
		auto it = buffers.find(socket.data());
		if (it != buffers.end())
			it->timeout->start(RequestTimeout);
		if (socket->write(resp) < 0 || socket->write(body) < 0)
		{
			if (socket) socket->abort();
		}
		else if (socket)
		{
			constexpr qint64 immediateLimit = 4 * 1024 * 1024;
			const qint64 queued = socket->bytesToWrite();
			if (queued > 0 && queued <= immediateLimit)
				socket->flush();
			if (socket) socket->disconnectFromHost();
		}
	}

	void McpServer::HandleHttpRequest(QPointer<QTcpSocket> socket, const QByteArray& method, const QByteArray& path, const QByteArray& body)
	{
		if (method == "OPTIONS")
		{
			SendHttpResponse(socket, 204, "No Content", "text/plain", QByteArray());
			return;
		}
		if (method == "GET" && (path == "/health" || path == "/"))
		{
			QJsonObject health;
			health["ok"] = true;
			health["app"] = "Mine-imator";
			health["protocol"] = "2025-03-26";
			health["port"] = int(listenPort);
			health["assets_ready"] = IsAssetsReady();
			health["window_state"] = global::_app ? global::_app->window_state.QStr() : QString();
			SendHttpResponse(socket, 200, "OK", "application/json", QJsonDocument(health).toJson(QJsonDocument::Compact));
			return;
		}
		if (path != "/mcp" && path != "/")
		{
			SendHttpResponse(socket, 404, "Not Found", "text/plain", "not found");
			return;
		}
		if (method != "POST")
		{
			SendHttpResponse(socket, 405, "Method Not Allowed", "text/plain", "method not allowed");
			return;
		}
		if (dispatching)
		{
			SendHttpResponse(socket, 503, "Service Unavailable", "text/plain", "another MCP request is running");
			return;
		}

		QJsonParseError err;
		QJsonDocument doc = QJsonDocument::fromJson(body, &err);
		if (err.error != QJsonParseError::NoError)
		{
			QJsonDocument scalar = QJsonDocument::fromJson(QByteArray("[") + body + "]");
			bool validScalar = scalar.isArray() && scalar.array().size() == 1;
			QJsonObject reply = MakeRpcError(QJsonValue(), validScalar ? -32600 : -32700,
				validScalar ? QString("Invalid request") : "Parse error: " + err.errorString());
			SendHttpResponse(socket, 200, "OK", "application/json", QJsonDocument(reply).toJson(QJsonDocument::Compact));
			return;
		}

		QScopedValueRollback<bool> guard(dispatching, true);
		QByteArray response;
		if (doc.isObject())
		{
			bool notification = false;
			QJsonObject reply = DispatchJsonRpc(doc.object(), notification);
			if (!notification)
			{
				response = QJsonDocument(reply).toJson(QJsonDocument::Compact);
				if (size_t(response.size()) > McpHttp::MaxReplyBytes)
					response = QJsonDocument(MakeRpcError(reply["id"], -32000, "Response too large")).toJson(QJsonDocument::Compact);
			}
		}
		else
		{
			QJsonArray batch = doc.array();
			if (batch.isEmpty() || batch.size() > MaxBatchSize || BatchDuplicateIds(batch))
			{
				response = QJsonDocument(MakeRpcError(QJsonValue(), -32600, "Invalid request batch")).toJson(QJsonDocument::Compact);
			}
			else
			{
				for (const QJsonValue& entry : batch)
				{
					bool notification = false;
					QJsonObject reply;
					if (!entry.isObject())
						reply = MakeRpcError(QJsonValue(), -32600, "Invalid request");
					else if (ValidEnvelope(entry.toObject()) && entry.toObject()["method"].toString() == "initialize" && entry.toObject().contains("id"))
						reply = MakeRpcError(entry.toObject()["id"], -32600, "Initialize cannot be batched");
					else
						reply = DispatchJsonRpc(entry.toObject(), notification);
					if (notification)
						continue;
					QByteArray encoded = QJsonDocument(reply).toJson(QJsonDocument::Compact);
					if (size_t(response.size()) + size_t(encoded.size()) + McpHttp::MaxBodyBytes + McpHttp::MaxHeaderBytes > McpHttp::MaxReplyBytes)
						encoded = QJsonDocument(MakeRpcError(reply["id"], -32000, "Batch response too large")).toJson(QJsonDocument::Compact);
					response += response.isEmpty() ? '[' : ',';
					response += encoded;
				}
				if (!response.isEmpty())
					response += ']';
			}
		}
		if (response.isEmpty())
			SendHttpResponse(socket, 202, "Accepted", "application/json", QByteArray());
		else
			SendHttpResponse(socket, 200, "OK", "application/json", response);
	}

	QJsonObject McpServer::DispatchJsonRpc(const QJsonObject& req, bool& isNotification)
	{
		QJsonValue id = req.value("id");
		isNotification = false;
		if (!ValidEnvelope(req))
			return MakeRpcError(QJsonValue(), -32600, "Invalid request");

		QString method = req["method"].toString();
		if (id.isUndefined())
		{
			isNotification = true;
			return QJsonObject();
		}
		if (req.contains("params") && !req["params"].isObject())
			return MakeRpcError(id, -32602, "Params must be an object");
		QJsonObject params = req["params"].toObject();
		QJsonObject result;
		try
		{
			if ((method == "tools/list" || method == "resources/list" || method == "resources/templates/list") &&
				params.contains("cursor"))
				throw RpcError{-32602, "Invalid cursor"};
			if (method == "initialize")
				result = HandleInitialize(params);
			else if (method == "ping")
				result = QJsonObject();
			else if (method == "tools/list")
				result = HandleToolsList();
			else if (method == "tools/call")
				result = HandleToolsCall(params);
			else if (method == "resources/list")
				result = HandleResourcesList();
			else if (method == "resources/templates/list")
				result = QJsonObject{{"resourceTemplates", QJsonArray()}};
			else if (method == "resources/read")
				result = HandleResourcesRead(params);
			else
				return MakeRpcError(id, -32601, "Method not found: " + method);
		}
		catch (const RpcError& ex)
		{
			return MakeRpcError(id, ex.code, ex.message);
		}
		catch (const QString& ex)
		{
			return MakeRpcError(id, -32000, ex);
		}
		catch (const std::exception& ex)
		{
			return MakeRpcError(id, -32000, QString::fromUtf8(ex.what()));
		}
		catch (...)
		{
			return MakeRpcError(id, -32000, "Unknown C++ exception during MCP call");
		}
		return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
	}

	QJsonObject McpServer::HandleInitialize(const QJsonObject& params)
	{
		if (params.contains("protocolVersion") && !params["protocolVersion"].isString())
			throw RpcError{-32602, "Protocol version must be a string"};
		if ((params.contains("capabilities") && !params["capabilities"].isObject()) ||
			(params.contains("clientInfo") && !params["clientInfo"].isObject()))
			throw RpcError{-32602, "Client capabilities and info must be objects"};
		QJsonObject caps;
		caps["tools"] = QJsonObject();
		caps["resources"] = QJsonObject();
		QJsonObject info;
		info["name"] = "mineimator";
		info["version"] = "1.3.9";
		QJsonObject res;
		res["protocolVersion"] = "2025-03-26";
		res["capabilities"] = caps;
		res["serverInfo"] = info;
		return res;
	}

	QJsonObject McpServer::HandleToolsList()
	{
		QJsonArray tools;
		tools.append(MakeToolDef("get_app_state", "Get live Mine-imator project, playback, renderer, and selection state.", QJsonObject()));
		{
			QJsonObject p;
			p["camera_save_id"] = QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 256},
				{"description", "Inspect this camera instead of the current default preview camera"}};
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "Planned video start; default 0"}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "Exclusive planned video end; default timeline length"}};
			p["start_marker_save_id"] = MakeProp("string", "Optional authored cue start, paired with end_marker_save_id");
			p["end_marker_save_id"] = MakeProp("string", "Exclusive authored cue end; use the marker save_id");
			p["use_timeline_region"] = MakeProp("boolean", "Use the editor\u0027s selected timeline range instead of frame or marker bounds");
			p["fps"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 240}, {"description", "Planned output FPS; default 30"}};
			tools.append(MakeToolDef("get_shot_context", "Read the exact default preview camera or an explicit camera, its current local lens settings and authored keyframe span, scene camera/light counts and a non-rendering video range estimate. Readiness fields describe current editor gates, not guaranteed GPU or output-file success.", p));
		}
		{
			QJsonObject p;
			p["preset"] = MakeProp("string", "Optional loaded .mirender filename to inspect, as returned by project_action list_presets");
			tools.append(MakeToolDef("get_render_capabilities", "Read native selected render presets and stored settings, optional candidate preset compatibility, and operation-specific preview/export limits. Does not apply presets or test GPU/codec availability.", p));
		}
		{
			QJsonObject p;
			p["offset"] = QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}, {"description", "Skip matching timelines in native list order"}};
			p["limit"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 256}, {"description", "Return at most this many matching timelines; default 128 for queries"}};
			p["type_ids"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 32}, {"uniqueItems", true},
				{"items", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}}},
				{"description", "Match any native numeric type_id; see e_tl_type in list_enums"}};
			p["parent_save_id"] = QJsonObject{{"anyOf", QJsonArray{QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 256}}, QJsonObject{{"type", "null"}}}},
				{"description", "Exact direct parent save_id, or null for root timelines"}};
			p["name_contains"] = QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", 256}, {"description", "Case-insensitive substring of display name"}};
			p["selected"] = MakeProp("boolean", "Match local timeline selection");
			p["compact"] = MakeProp("boolean", "Return identity, hierarchy and local selection/visibility/lock flags without transforms or keyframe counts");
			tools.append(MakeToolDef("list_timelines", "List scene timelines; optional filters and pagination bound query results. With no arguments returns the legacy full list. Page offsets are relative to the filtered native order and may change after scene edits.", p));
		}

		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id (preferred)");
			p["name"] = MakeProp("string", "Timeline display name");
			AddKeyframePageProps(p);
			tools.append(MakeToolDef("get_timeline", "Inspect a timeline's properties, transforms, and keyframes.", p));
		}
		{
			QJsonObject p;
			QJsonObject ids = MakeArrayProp("string", "Timeline save_ids in request order");
			ids["minItems"] = 1;
			ids["maxItems"] = 32;
			ids["uniqueItems"] = true;
			p["save_ids"] = ids;
			p["include_keyframes"] = MakeProp("boolean", "Include keyframes (default true)");
			p["include_children"] = MakeProp("boolean", "Include descendant summaries (default false)");
			AddKeyframePageProps(p);
			tools.append(MakeToolDef("get_timelines", "Inspect up to 32 timelines in one read-only scene snapshot; pagination applies independently per timeline.", p, {"save_ids"}));
		}
		{
			QJsonObject p;
			p["type"] = MakeProp("string", "Object type: character, camera, cube, sphere, cylinder, cone, surface, point_light, spot_light, area_light, text, item, block, particle_spawner, folder, controller (null), audio_track, path");
			p["name"] = MakeProp("string", "Optional custom display name");
			p["parent_save_id"] = MakeProp("string", "Optional parent timeline save_id");
			p["values"] = MakeProp("object", "Optional map of e_value names to initial values (e.g. POS_X, POS_Y, POS_Z, ROT_Z, SCA_X, LIGHT_COLOR)");
			p["block_name"] = MakeProp("string", "Minecraft block identifier for block objects");
			p["character_model"] = MakeProp("string", "Minecraft character model identifier");
			p["text"] = MakeProp("string", "Initial text for text objects");
			p["skin_path"] = MakeProp("string", "Optional skin file path");
			p["texture_path"] = MakeProp("string", "Optional shape texture file path");
			p["look_at"] = MakeArrayProp("number", "Optional target position [x,y,z] for a root object", 3);
			tools.append(MakeToolDef("create_object", "Create a new object/timeline in the scene.", p, {"type"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			tools.append(MakeToolDef("delete_timeline", "Delete a timeline from the scene.", p));
			tools.append(MakeToolDef("duplicate_timeline", "Duplicate a timeline in the scene.", p));
		}
		{
			QJsonObject p;
			p["save_ids"] = MakeArrayProp("string", "List of save_ids to select (empty deselects all)");
			tools.append(MakeToolDef("select_timelines", "Select timelines by save_id or deselect all.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Current timeline display name");
			p["new_name"] = MakeProp("string", "New display name");
			tools.append(MakeToolDef("rename_timeline", "Rename a timeline.", p, {"new_name"}));
		}
		{
			QJsonObject p;
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"description", "Distinct timeline save_ids and new display names."},
				{"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
					{"save_id", MakeProp("string", "Timeline save_id")}, {"new_name", MakeProp("string", "New name")}}},
					{"required", QJsonArray{"save_id", "new_name"}}, {"additionalProperties", false}}}};
			tools.append(MakeToolDef("rename_timelines", "Rename multiple timelines atomically in one native undo action.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Child timeline save_id");
			p["parent_save_id"] = MakeProp("string", "New parent timeline save_id, or 'root'");
			p["space"] = MakeProp("string", "local (keep authored channels) or world (preserve transforms under static translation-only root controllers)");
			tools.append(MakeToolDef("set_timeline_parent", "Reparent a timeline in one native undo action without changing selection. Local links keep authored channels; world links compensate all position keys under static translation-only root controllers.", p, {"save_id", "parent_save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["hide"] = MakeProp("boolean", "Hide timeline");
			p["lock"] = MakeProp("boolean", "Lock timeline");
			p["ghost"] = MakeProp("boolean", "Ghost mode");
			tools.append(MakeToolDef("set_timeline_flags", "Set hide, lock, or ghost flags on one timeline. Each changed flag is a separate undo step.", p));
		}
		{
			QJsonObject p;
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"quick", "standard", "realistic"}}};
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"save_id", MakeProp("string", "Timeline save_id")}, {"visible", MakeProp("boolean", "Native renderer visibility flag")}}},
				{"required", QJsonArray{"save_id", "visible"}}, {"additionalProperties", false}};
			p["targets"] = QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}};
			tools.append(MakeToolDef("set_renderer_visibility", "Set the native visibility mask for one renderer across explicit timelines in one undo action. Other renderer flags, authored visibility, selection and child timelines are unchanged.", p, {"renderer", "targets"}));
		}
		{
			QJsonObject p;
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"save_id", MakeProp("string", "Light timeline save_id")}, {"shadows", MakeProp("boolean", "Enable native light shadow casting")}}},
				{"required", QJsonArray{"save_id", "shadows"}}, {"additionalProperties", false}};
			p["targets"] = QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}};
			tools.append(MakeToolDef("set_light_shadows", "Toggle native shadow casting for up to 256 explicit point, spot or area lights in one undo step. Not recursive; no animation or selection changes.", p, {"targets"}));
		}
		{
			QJsonObject p;
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"save_id", MakeProp("string", "Light timeline save_id")},
				{"mode", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"legacy", "inverse_square"}}}}}},
				{"required", QJsonArray{"save_id", "mode"}}, {"additionalProperties", false}};
			p["targets"] = QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}};
			tools.append(MakeToolDef("set_light_falloff", "Select native legacy or realistic inverse-square light falloff for up to 256 explicit lights in one undo action. No animation, child timeline, selection or light strength changes.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Area light timeline save_id");
			QJsonObject shape = MakeProp("string", "Static projected area shape; disk uses LIGHT_AREA_SIZE_X as diameter and preserves the stored Z size.");
			shape["enum"] = QJsonArray{"rectangle", "disk"};
			p["shape"] = shape;
			tools.append(MakeToolDef("set_area_light_shape", "Select a rectangular or circular projected area light. One undo step; does not change animation or simulate a physical soft-shadow emitter.", p, {"save_id", "shape"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Spot or area light timeline save_id");
			p["frame"] = MakeProp("integer", "Existing animated keyframe; omit for static lights or evaluated read");
			p["texture_save_id"] = QJsonObject{{"type", QJsonArray{"string", "null"}}, {"description", "Imported ready texture save_id or null to clear"}};
			p["offset"] = MakeArrayProp("number", "Native horizontal and vertical projected offsets", 2);
			p["repeat"] = MakeArrayProp("number", "Native nonnegative horizontal and vertical repeats", 2);
			tools.append(MakeToolDef("configure_light_gobo", "Read or edit the native projected gobo texture, offsets and repeats on a spot or area light. One undo action for changed properties; existing animated keys only. Null texture clears while preserving offset and repeat unless supplied.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Point, spot or area light timeline save_id");
			p["frame"] = MakeProp("integer", "Existing animated keyframe; omit for static lights or evaluated read");
			p["range"] = MakeProp("number", "Native nonnegative light range");
			p["size"] = MakeProp("number", "Native source size for point or spot lights");
			p["width"] = MakeProp("number", "Projected rectangular area light X size");
			p["height"] = MakeProp("number", "Projected rectangular area light Z size");
			p["diameter"] = MakeProp("number", "Projected disk diameter; stored Z size is preserved");
			p["fade"] = MakeProp("number", "Legacy distance fade, 0 to 1");
			p["spot_radius"] = MakeProp("number", "Native spotlight cone radius, 1 to 150");
			p["spot_sharpness"] = MakeProp("number", "Native spotlight sharpness, 0 to 1");
			tools.append(MakeToolDef("configure_light_beam", "Read or edit native light beam geometry, range and falloff edge as one undo action. Existing animated keys only. Applicable fields depend on light type, projected shape and falloff mode.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["position"] = MakeArrayProp("number", "Authored native XYZ rotation pivot in local geometry coordinates", 3);
			p["enabled"] = MakeProp("boolean", "Override the native template pivot; defaults to true when position is provided");
			tools.append(MakeToolDef("set_rotation_pivot", "Inspect or edit a native rotation pivot. This moves the local geometry relative to the transform origin, without rewriting transform keys. Pivot coordinates and override flag are separate native undo actions when both change.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("integer", "Optional frame number to create/update a keyframe; defaults to current marker");
			p["values"] = MakeProp("object", "Map of e_value names (e.g. POS_X, ROT_Y, SCA_Z, ALPHA, RGB_MUL '#RRGGBB', CAM_FOV, LIGHT_STRENGTH, TEXT, TRANSITION) to values");
			p["look_at"] = MakeArrayProp("number", "Optional target [x,y,z] for a root object", 3);
			p["ease_in"] = MakeArrayProp("number", "Optional Bezier input control point [x,y]", 2);
			p["ease_out"] = MakeArrayProp("number", "Optional Bezier output control point [x,y]", 2);
			tools.append(MakeToolDef("set_timeline_values", "Set one or more keyframeable properties on a timeline at any frame.", p, {"values"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Point, spot or area light timeline save_id");
			p["kelvin"] = QJsonObject{{"type", "number"}, {"minimum", 1000}, {"maximum", 20000},
				{"description", "Approximate artistic color temperature in kelvin; 6500 sets exact white. Replaces LIGHT_COLOR, not light intensity."}};
			p["frame"] = MakeProp("number", "Optional nonnegative integer frame; creates or edits native color keyframe");
			tools.append(MakeToolDef("set_light_temperature", "Set the existing editable light color from an approximate Kelvin conversion.", p, {"save_id", "kelvin"}));
		}
		{
			QJsonObject p;
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"save_id", MakeProp("string", "Point, spot or area light save_id")},
				{"frame", MakeProp("integer", "Existing light keyframe")},
				{"strength", MakeProp("number", "Native nonnegative light strength, 1 is default")},
				{"volume_strength", MakeProp("number", "Native nonnegative volumetric strength")},
				{"specular_strength", MakeProp("number", "Native nonnegative specular strength")},
				{"color", MakeProp("string", "RGB color #RRGGBB")},
				{"kelvin", MakeProp("number", "Approximate native artistic Kelvin conversion, 1000 to 20000, instead of color")}}},
				{"required", QJsonArray{"save_id", "frame"}}, {"additionalProperties", false}};
			p["targets"] = QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}};
			tools.append(MakeToolDef("set_light_output_keys", "Author native light strength, volume, specular and RGB or Kelvin color across existing light keyframes in one undo action. Other key channels, selection and marker are unchanged.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("integer", "Nonnegative frame position");
			p["values"] = MakeProp("object", "Optional map of e_value names to values");
			p["look_at"] = MakeArrayProp("number", "Optional target [x,y,z] for a root object", 3);
			p["ease_in"] = MakeArrayProp("number", "Optional Bezier input control point [x,y]", 2);
			p["ease_out"] = MakeArrayProp("number", "Optional Bezier output control point [x,y]", 2);
			tools.append(MakeToolDef("add_keyframe", "Add or update a keyframe on a timeline at the given frame.", p, {"frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			QJsonObject frame = MakeProp("integer", "Frame of an existing keyframe");
			frame["minimum"] = 0;
			p["frame"] = frame;
			p["transition"] = MakeProp("string", "Native transition name from list_enums");
			p["ease_in"] = MakeArrayProp("number", "Bezier first control point [x,y]; x from 0 to 1", 2);
			p["ease_out"] = MakeArrayProp("number", "Bezier second control point [x,y]; x from 0 to 1", 2);
			tools.append(MakeToolDef("set_keyframe_curve", "Edit the outgoing segment easing of an existing keyframe. Omitted controls are preserved; supplying a control point selects bezier.", p, {"frame"}));
		}
		{
			QJsonObject frame = MakeProp("integer", "Frame of an existing animated keyframe");
			frame["minimum"] = 0;
			QJsonObject channel = MakeProp("string", "Local position, rotation or scale channel");
			QJsonArray names;
			for (const char* name : ChannelCurves::Names)
				names.append(QString::fromLatin1(name));
			channel["enum"] = names;
			QJsonObject p{{"save_id", MakeProp("string", "Timeline save_id")}, {"frame", frame}, {"channel", channel},
				{"ease_in", MakeArrayProp("number", "Independent Bezier first [x,y]; x 0 to 1, y ±1000000", 2)},
				{"ease_out", MakeArrayProp("number", "Independent Bezier second [x,y]; x 0 to 1, y ±1000000", 2)},
				{"clear", MakeProp("boolean", "Remove override and use shared keyframe easing")}};
			tools.append(MakeToolDef("set_keyframe_channel_curve",
				"Set both controls of an independent outgoing Bezier channel, or clear it. Existing unlocked animated root leaf timeline only. Save as project format 40 when overrides exist.",
				p, {"save_id", "frame", "channel"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			QJsonObject frame = MakeProp("integer", "Nonnegative frame position");
			frame["minimum"] = 0;
			QJsonObject item;
			item["type"] = "object";
			item["properties"] = QJsonObject{{"frame", frame}, {"values", MakeProp("object", "Optional e_value name to value map")}};
			item["required"] = QJsonArray{"frame"};
			item["additionalProperties"] = false;
			QJsonObject keyframes = MakeProp("array", "Keyframes in application order; frame positions must be unique");
			keyframes["items"] = item;
			keyframes["minItems"] = 1;
			keyframes["maxItems"] = MaxKeyframeBatch;
			p["keyframes"] = keyframes;
			p["include_values"] = MakeProp("boolean", "Include created status and actual nondefault values after each edit (default false)");
			tools.append(MakeToolDef("set_keyframes", "Validate and apply multiple keyframes to one timeline in order. Existing unspecified values are retained; new frames capture the current pose. Undo uses separate native history actions.", p, {"keyframes"}));
		}
		{
			QJsonObject frame = MakeProp("integer", "Existing nonnegative keyframe position");
			frame["minimum"] = 0;
			QJsonObject item{{"type", "object"},
				{"properties", QJsonObject{
					{"save_id", MakeProp("string", "Timeline save_id")},
					{"frame", frame},
					{"position", MakeArrayProp("number", "Local [x,y,z] position", 3)}}},
				{"required", QJsonArray{"save_id", "frame", "position"}},
				{"additionalProperties", false}};
			QJsonObject targets = MakeProp("array", "Existing keyframes on unlocked, animated root leaf timelines");
			targets["items"] = item;
			targets["minItems"] = 1;
			targets["maxItems"] = MaxKeyframeBatch;
			tools.append(MakeToolDef("set_keyframe_positions",
				"Set local positions of existing keyframes on multiple root leaf timelines as one native undo action. The editor must be paused. No keyframes are created.",
				QJsonObject{{"targets", targets}}, {"targets"}));
		}
		{
			QJsonObject frame = MakeProp("integer", "Existing nonnegative keyframe position");
			frame["minimum"] = 0;
			QJsonObject item{{"type", "object"},
				{"properties", QJsonObject{
					{"save_id", MakeProp("string", "Timeline save_id")},
					{"frame", frame},
					{"position", MakeArrayProp("number", "Optional local XYZ position", 3)},
					{"rotation", MakeArrayProp("number", "Optional local XYZ Euler angles in degrees", 3)},
					{"scale", MakeArrayProp("number", "Optional local XYZ scale", 3)}}},
				{"required", QJsonArray{"save_id", "frame"}}, {"additionalProperties", false}};
			QJsonObject targets = MakeProp("array", "Existing keyframes with at least one transform group per target");
			targets["items"] = item;
			targets["minItems"] = 1;
			targets["maxItems"] = MaxKeyframeBatch;
			tools.append(MakeToolDef("set_keyframe_transforms",
				"Set authored local transform groups on existing keyframes across root or nested timelines, including model parts. One native undo action. Does not create keys, move the marker, change selection or edit unspecified channels, easing, IK and other modifier settings.",
				QJsonObject{{"targets", targets}}, {"targets"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Source timeline save_id");
			p["start_frame"] = MakeProp("integer", "First included source frame");
			p["end_frame"] = MakeProp("integer", "Last included source frame");
			p["output_path"] = MakeProp("string", "Absolute path to a new .miframes file");
			tools.append(MakeToolDef("save_animation_clip", "Save authored base transform and easing keys from one timeline as a reusable native .miframes clip. Existing files are never replaced.", p, {"save_id","start_frame","end_frame","output_path"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Destination timeline save_id of the same type");
			p["path"] = MakeProp("string", "Absolute path to a clip saved by save_animation_clip");
			p["frame"] = MakeProp("integer", "Destination position of the first clip key");
			tools.append(MakeToolDef("apply_animation_clip", "Insert reusable local transform/easing keys with native FPS remapping and one undo action. Existing destination key collisions are rejected; other channels use destination defaults.", p, {"save_id","path","frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("integer", "Nonnegative frame position of keyframe to delete");
			tools.append(MakeToolDef("delete_keyframe", "Delete a keyframe on a timeline at the given frame.", p, {"frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			QJsonObject frames = MakeArrayProp("integer", "Unique existing frame positions; empty is a no-op");
			frames["items"] = QJsonObject{{"type", "integer"}, {"minimum", 0}};
			frames["minItems"] = 0;
			frames["maxItems"] = MaxKeyframeBatch;
			frames["uniqueItems"] = true;
			p["frames"] = frames;
			tools.append(MakeToolDef("delete_keyframes", "Delete existing keyframes on one timeline as one native history action. Validates all frames before editing.", p, {"frames"}));
		}
		{
			QJsonObject p;
			p["include_keys"] = MakeProp("boolean", "Include clip keyframe poses");
			tools.append(MakeToolDef("list_animation_layers", "List reusable project clips and ordered live cube layers.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Source cube save_id");
			p["name"] = MakeProp("string", "Reusable clip name");
			p["start_frame"] = MakeProp("integer", "First base keyframe to capture");
			p["end_frame"] = MakeProp("integer", "Last base keyframe to capture");
			tools.append(MakeToolDef("create_animation_layer_clip", "Capture linear base TRS keyframes as an immutable reusable clip in the project.", p, {"save_id", "name", "start_frame", "end_frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Unconstrained cube save_id in a cube/folder hierarchy");
			p["clip_id"] = MakeProp("string", "Reusable clip id");
			p["layer_id"] = MakeProp("string", "Existing layer id to update; omit to add");
			p["start_frame"] = MakeProp("number", "Start frame in project time");
			p["speed"] = MakeProp("number", "Positive playback speed");
			p["cycles"] = MakeProp("integer", "Finite clip repeat count 1–256; default one for new layers, preserve existing when omitted");
			p["weight"] = MakeProp("number", "Override blend weight from 0 to 1");
			p["mask"] = MakeProp("integer", "TRS bitmask: position 7, rotation 56, scale 448, all 511");
			p["enabled"] = MakeProp("boolean", "Enable layer");
			p["order"] = MakeProp("integer", "Zero-based layer order; omit to preserve or append");
			tools.append(MakeToolDef("set_animation_layer", "Add or update an ordered live linear TRS override layer without changing base keyframes.", p, {"save_id", "clip_id", "start_frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Cube save_id");
			p["layer_id"] = MakeProp("string", "Layer id");
			tools.append(MakeToolDef("remove_animation_layer", "Remove one live layer using native undo history.", p, {"save_id", "layer_id"}));
		}
		{
			QJsonObject ids = MakeProp("array", "Complete enabled layer id set; empty mutes all");
			ids["items"] = QJsonObject{{"type", "string"}};
			QJsonObject p{{"save_id", MakeProp("string", "Cube save_id")}, {"layer_ids", ids}};
			tools.append(MakeToolDef("set_animation_layer_active_set", "Enable exactly the listed layers on one cube in one native undo action. Preserves order, clips, base keys and selection.", p, {"save_id", "layer_ids"}));
		}
		{
			QJsonObject p;
			p["clip_id"] = MakeProp("string", "Unused reusable clip id");
			tools.append(MakeToolDef("delete_animation_layer_clip", "Delete an unused clip using native undo history.", p, {"clip_id"}));
		}
		{
			QJsonObject p;
			p["clip_id"] = MakeProp("string", "Reusable clip id");
			p["new_name"] = MakeProp("string", "New clip name (1 to 256 characters after trimming)");
			tools.append(MakeToolDef("rename_animation_layer_clip", "Rename a reusable clip without changing its instances, using native undo history.", p, {"clip_id", "new_name"}));
		}
		{
			QJsonObject p{{"clip_id", MakeProp("string", "Reusable live animation clip id")},
				{"path", MakeProp("string", "Absolute path to a new .miclip file in an existing directory")}};
			tools.append(MakeToolDef("export_animation_layer_clip", "Save a reusable linear TRS live-layer clip with original source tempo. Does not change project, layer instances or base keys.", p, {"clip_id", "path"}));
		}
		{
			QJsonObject p{{"path", MakeProp("string", "Absolute path to an existing .miclip file (up to 128 KiB)")},
				{"name", MakeProp("string", "Optional new clip name")}};
			tools.append(MakeToolDef("import_animation_layer_clip", "Validate and import a live-layer clip as one library undo action. Source tempo and keys are preserved. Does not attach a layer or change base keys.", p, {"path"}));
		}
		{
			QJsonObject p;
			p["marker"] = MakeProp("number", "Set current timeline frame");
			p["tempo"] = MakeProp("number", "Set project FPS/tempo");
			p["playing"] = MakeProp("boolean", "Start or stop playback");
			p["repeat"] = MakeProp("string", "Loop mode: off, repeat, seamless");
			tools.append(MakeToolDef("set_playback", "Control timeline frame, FPS, playback, and loop mode.", p));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera timeline save_id");
			p["camera_name"] = MakeProp("string", "Camera timeline display name");
			p["effect"] = MakeProp("string", "Camera effect name: smaa, outline, heat_distortion, curves, remove_background, bilateral_blur, emission_glow, bloom, dof, vignette, vhs, grain, ca, distort, color_correction, pixelate, fade, shake, lens_dirt, light_management, motion_blur");
			p["values"] = MakeProp("object", "Optional initial effect values");
			tools.append(MakeToolDef("add_camera_effect", "Attach a camera post-processing effect to a camera timeline.", p, {"effect"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Target timeline save_id");
			p["name"] = MakeProp("string", "Target timeline display name");
			p["modifier"] = MakeProp("string", "Modifier name: audio_reactive, shake, frameskip, look_at, ik, bend_ik, copy_pos, copy_rot, copy_scale, copy_bend, limit_pos, limit_rot, limit_scale, limit_bend, path, fog_noise, fog_color_ramp, fog_emissive, fog_wind, fog_density_path, fog_voxel, fog_top_cutoff");
			p["values"] = MakeProp("object", "Optional initial modifier values");
			tools.append(MakeToolDef("add_modifier", "Attach a modifier to a timeline.", p, {"modifier"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Surface timeline save_id");
			p["name"] = MakeProp("string", "Surface timeline display name");
			p["enabled"] = MakeProp("boolean", "Enable planar mirror");
			p["mix"] = MakeProp("number", "Reflectivity 0..1");
			p["roughness"] = MakeProp("number", "Roughness 0..1");
			p["tint"] = MakeProp("string", "Hex tint color #RRGGBB");
			tools.append(MakeToolDef("set_planar_mirror", "Configure real-time planar mirror reflection on a surface timeline.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Shape timeline save_id");
			p["name"] = MakeProp("string", "Shape timeline display name");
			p["enabled"] = MakeProp("boolean", "Enable 3D smoke simulation");
			p["emit"] = MakeProp("boolean", "Emit smoke");
			p["live_preview"] = MakeProp("boolean", "Enable live solver preview");
			p["density"] = MakeProp("number", "Smoke density 0..5");
			p["buoyancy"] = MakeProp("number", "Buoyancy -2..5");
			p["dissipation"] = MakeProp("number", "Dissipation 0.5..1.0");
			p["resolution"] = MakeProp("number", "Voxel grid resolution 8..64");
			p["reset"] = MakeProp("boolean", "Reset solver state");
			p["bake"] = MakeProp("boolean", "Bake simulation to disk cache");
			tools.append(MakeToolDef("configure_smoke_simulation", "Configure, reset, or bake 3D Eulerian smoke simulation on a shape timeline.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Renderable shape timeline save_id");
			tools.append(MakeToolDef("get_shader_graph", "Get a timeline material node graph and its connected outputs.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Renderable shape timeline save_id");
			p["graph"] = QJsonObject{
				{"description", "Version 1 typed uniform graph, version 2 spatial graph, version 3 extended math graph, version 4 UV gradient graph, version 5 RGB channel graph, version 6 scalar range graph, version 7 HSV color graph, version 8 UV stripes graph, version 9 color temperature graph, or null to clear. Nodes use positive integer id, scalar/color value or typed inputs. Base ops: scalar, color, add, subtract, multiply, mix, clamp01, scale_color. Version 2 requires one uv_checker node with integer cells 1-64. Version 3 requires at least one of divide, minimum, maximum, absolute, one_minus; it may also include one uv_checker. Version 4 requires one uv_gradient with axis u or v, integer steps 2-256 and two RGB input node IDs; the gradient must connect directly to tint and be the sole spatial node. Version 5 requires at least one of red, green, blue or rgb_luma (RGB input to scalar), or combine_rgb (three scalar inputs to RGB, in r,g,b order). rgb_luma uses 0.2126/0.7152/0.0722 weights in graph numeric space without gamma conversion. Version 6 requires at least one of remap01 or smoothstep (scalar value, low, high), or step (scalar value, edge). remap01 clamps the normalized position from low to high, including reversed ranges; smoothstep applies t*t*(3-2*t). Equal bounds are rejected. step returns zero below edge and one otherwise. Version 7 requires at least one of hue_shift (RGB, scalar turns; negatives allowed, one is a full turn) or hsv_saturation (RGB, nonnegative scalar factor; saturation clamped to one, HSV value preserved). RGB inputs must be in [0,1]; no gamma conversion. Versions 5, 6 and 7 may include a single checker or gradient under the same spatial restrictions. Version 8 requires one uv_stripes node with axis u or v, 1-64 cells (each cell is one low/high pair) and two RGB inputs; it must be the sole spatial node and connect directly to tint. Version 9 requires color_temperature, one scalar input from 1000 to 20000 kelvin, RGB output using native artistic light conversion (6500 exact white). May include one existing spatial node under the same restrictions. Math is scalar or componentwise RGB, with matching input types; division by zero is rejected. Checker may drive tint, but roughness, metallic and emissive must remain spatially invariant. Existing texture map precedence is unchanged."},
				{"anyOf", QJsonArray{QJsonObject{{"type", "object"}}, QJsonObject{{"type", "null"}}}}
			};
			tools.append(MakeToolDef("set_shader_graph", "Atomically replace or clear a shape timeline material node graph, with native undo.", p, {"save_id", "graph"}));
		}
		{
			QJsonObject p{{"save_id", MakeProp("string", "Shape timeline save_id")},
				{"node_ids", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "integer"}, {"minimum", 1}}},
					{"minItems", 1}, {"maxItems", int(MaterialGraph::MaxNodes)}, {"uniqueItems", true}}}};
			tools.append(MakeToolDef("duplicate_shader_graph_nodes", "Duplicate distinct existing graph nodes as one native undo action. Return original and new IDs; remap only cloned internal inputs, keep external inputs and material outputs unchanged. The sole spatial node cannot be duplicated.", p, {"save_id", "node_ids"}));
		}
		{
			QJsonObject p{{"save_id", MakeProp("string", "Shape timeline save_id")},
				{"output_path", MakeProp("string", "Absolute path to a new .migraph file in an existing directory")}};
			tools.append(MakeToolDef("export_shader_graph", "Save the committed validated material graph as canonical JSON for reuse. Existing files are not replaced; scene and history are unchanged.", p, {"save_id", "output_path"}));
		}
		{
			QJsonObject p{{"save_id", MakeProp("string", "Shape timeline save_id")},
				{"path", MakeProp("string", "Absolute path to an existing .migraph file (up to 64 KiB)")}};
			tools.append(MakeToolDef("import_shader_graph", "Validate a reusable material graph file, then apply it as one native undo action. Invalid files leave the current graph untouched.", p, {"save_id", "path"}));
		}
		{
			tools.append(MakeToolDef("list_material_presets", "List built-in curated PBR/procedural material graph presets and shader graph compile cache stats.", QJsonObject{}));
		}
		{
			QJsonObject p{{"save_id", MakeProp("string", "Shape timeline save_id")},
				{"preset_id", MakeProp("string", "Preset id from list_material_presets")}};
			tools.append(MakeToolDef("apply_material_preset", "Apply a built-in curated material graph preset to a shape timeline as one native undo action.", p, {"save_id", "preset_id"}));
		}
		{
			QJsonObject p;
			p["samples"] = MakeProp("number", "Render samples");
			p["shadows"] = MakeProp("boolean", "Enable shadows");
			p["planar_mirrors"] = MakeProp("boolean", "Enable planar mirrors globally");
			p["smoke_simulation"] = MakeProp("boolean", "Enable 3D smoke simulation globally");
			p["preset"] = MakeProp("string", "Optional loaded .mirender preset filename (e.g. 'balanced.mirender')");
			QJsonObject presetRenderer = MakeProp("string", "Renderer for preset loading; defaults to the active render editor, or standard if none");
			presetRenderer["enum"] = QJsonArray{"standard", "realistic"};
			p["renderer"] = presetRenderer;
			tools.append(MakeToolDef("set_render_settings", "Configure project render settings or load a render preset.", p));
		}
		{
			tools.append(MakeToolDef("get_color_grading", "Read the project color grading controls shared by Standard and Realistic rendering.", QJsonObject{}));
		}
		{
			QJsonObject p;
			p["tonemapper"] = MakeProp("string", "Tone mapper name from get_color_grading");
			p["exposure"] = MakeProp("number", "Scene exposure multiplier (nonnegative)");
			p["gamma"] = MakeProp("number", "Gamma (nonnegative; renderer floors effective gamma at 0.01)");
			p["warmth"] = MakeProp("number", "Display-referred creative warmth from -1 (cool) to 1 (warm); zero is neutral");
			p["lift"] = MakeProp("number", "Creative shadow lift from -1 to 1; zero is neutral");
			p["grade_gamma"] = MakeProp("number", "Creative midtone gamma from 0.1 to 4; one is neutral, distinct from technical gamma");
			p["gain"] = MakeProp("number", "Creative highlight gain from 0 to 4; one is neutral");
			p["lift_color"] = MakeProp("string", "Creative shadow color #RRGGBB; any grayscale is neutral");
			p["grade_gamma_color"] = MakeProp("string", "Creative midtone color #RRGGBB; any grayscale is neutral");
			p["gain_color"] = MakeProp("string", "Creative highlight color #RRGGBB; any grayscale is neutral");
			p["contrast"] = MakeProp("number", "Creative project contrast factor from 0 to 4; one is neutral");
			p["contrast_pivot"] = MakeProp("number", "Display-referred contrast center from 0 to 1; default 0.5");
			tools.append(MakeToolDef("set_color_grading", "Set project grading controls. All values are validated before editing; each changed control has its own native undo entry.", p));
		}
		{
			tools.append(MakeToolDef("get_grade_preset", "Read a version 1 creative project grade for reuse; excludes tone mapping, technical exposure/gamma and camera effects.", QJsonObject{}));
			QJsonObject fields;
			fields["format"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"mineimator-grade"}}};
			fields["version"] = QJsonObject{{"type", "integer"}, {"enum", QJsonArray{1}}};
			for (const QString& name : {QString("warmth"), QString("lift")})
				fields[name] = QJsonObject{{"type", "number"}, {"minimum", -1}, {"maximum", 1}};
			fields["grade_gamma"] = QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 4}};
			for (const QString& name : {QString("gain"), QString("contrast")})
				fields[name] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 4}};
			fields["contrast_pivot"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
			for (const QString& name : {QString("lift_color"), QString("grade_gamma_color"), QString("gain_color")})
				fields[name] = QJsonObject{{"type", "string"}, {"pattern", "^#[0-9A-Fa-f]{6}$"}};
			QJsonArray required;
			for (auto it = fields.constBegin(); it != fields.constEnd(); ++it)
				required.append(it.key());
			QJsonObject p;
			p["preset"] = QJsonObject{
				{"description", "Complete version 1 grade from get_grade_preset, or null to reset the creative grade."},
				{"anyOf", QJsonArray{QJsonObject{{"type", "object"}, {"properties", fields},
					{"required", required}, {"additionalProperties", false}}, QJsonObject{{"type", "null"}}}}
			};
			tools.append(MakeToolDef("apply_grade_preset", "Apply or reset the creative project grade as one native undo action, without changing technical or camera controls.", p, {"preset"}));
		}
		{
			QJsonObject p{{"output_path", MakeProp("string", "Absolute path to a new .migrade file in an existing directory")}};
			tools.append(MakeToolDef("export_grade_preset", "Save the current creative grade as a canonical reusable file, without changing scene, history, technical or camera controls. Existing files are not replaced.", p, {"output_path"}));
		}
		{
			QJsonObject p{{"path", MakeProp("string", "Absolute path to an existing .migrade file (up to 4096 bytes)")}};
			tools.append(MakeToolDef("import_grade_preset", "Validate a creative grade file and apply it as one native undo action. Invalid files leave the project unchanged; technical and camera controls are preserved.", p, {"path"}));
		}
		{
			tools.append(MakeToolDef("list_grade_presets", "List built-in cinematic color grading look presets (teal/orange, noir, golden hour, moonlight, vintage, high contrast, neutral).", QJsonObject{}));
		}
		{
			QJsonObject p{{"preset_id", MakeProp("string", "Preset id from list_grade_presets")}};
			tools.append(MakeToolDef("apply_named_grade_preset", "Apply a built-in cinematic look preset as one native undo action without modifying technical exposure/gamma or camera effects.", p, {"preset_id"}));
		}
		{
			QJsonObject p;
			QJsonObject preset = MakeProp("string", "Lighting rig preset: three_point, rembrandt, high_key, low_key_noir, golden_hour_rim, neon_cyberpunk");
			preset["enum"] = QJsonArray{"three_point", "rembrandt", "high_key", "low_key_noir", "golden_hour_rim", "neon_cyberpunk"};
			p["preset"] = preset;
			p["target_save_id"] = MakeProp("string", "Optional target timeline save_id to light around");
			p["target_pos"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional [x, y, z] target position if target_save_id is omitted"}};
			p["distance"] = QJsonObject{{"type", "number"}, {"minimum", 10}, {"maximum", 2000}, {"default", 120}, {"description", "Rig distance from target"}};
			p["intensity_scale"] = QJsonObject{{"type", "number"}, {"minimum", 0.05}, {"maximum", 10}, {"default", 1.0}, {"description", "Global light strength multiplier"}};
			p["name"] = MakeProp("string", "Optional folder name for the lighting rig");
			tools.append(MakeToolDef("create_lighting_rig", "Create a reusable studio cinematographic lighting rig (folder + positioned, Kelvin-calibrated lights aimed at a target).", p, {"preset"}));
		}
		{
			QJsonObject p;
			QJsonObject mode = MakeProp("string", "Camera rig motion: dolly, orbit, crane, dolly_zoom");
			mode["enum"] = QJsonArray{"dolly", "orbit", "crane", "dolly_zoom"};
			p["mode"] = mode;
			p["camera_save_id"] = MakeProp("string", "Optional existing camera save_id; creates a new camera if omitted");
			p["target_save_id"] = MakeProp("string", "Optional target timeline save_id");
			p["target_pos"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional [x, y, z] target position"}};
			p["start_frame"] = QJsonObject{{"type", "integer"}, {"minimum", 0}, {"default", 0}};
			p["end_frame"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"default", 60}};
			p["steps"] = QJsonObject{{"type", "integer"}, {"minimum", 2}, {"maximum", 64}, {"default", 9}};
			p["radius"] = QJsonObject{{"type", "number"}, {"minimum", 10}, {"maximum", 2000}, {"default", 140}};
			p["height"] = QJsonObject{{"type", "number"}, {"default", 35}};
			p["start_angle"] = QJsonObject{{"type", "number"}, {"default", 0}, {"description", "Orbit start angle in degrees"}};
			p["end_angle"] = QJsonObject{{"type", "number"}, {"default", 180}, {"description", "Orbit end angle in degrees"}};
			p["start_pos"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional [x, y, z] start position for dolly/crane/dolly_zoom"}};
			p["end_pos"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional [x, y, z] end position for dolly/crane/dolly_zoom"}};
			p["focal_mm"] = QJsonObject{{"type", "number"}, {"minimum", 8}, {"maximum", 400}, {"default", 50}, {"description", "Starting focal length in mm (used by dolly_zoom)"}};
			tools.append(MakeToolDef("create_camera_rig", "Author a cinematic camera motion rig (dolly, orbit, crane, or Vertigo dolly_zoom) with smooth keyframes aimed at a target.", p, {"mode"}));
		}
		{
			tools.append(MakeToolDef("get_lens_presets", "List cinema prime focal length presets (18mm-200mm) and cinema aspect/sensor presets.", QJsonObject{}));
		}
		{
			QJsonObject p{{"camera_save_id", MakeProp("string", "Camera save_id")},
				{"lens_preset", MakeProp("string", "Optional prime lens preset id (e.g. prime_35mm, prime_50mm, prime_85mm)")},
				{"aspect_preset", MakeProp("string", "Optional cinema aspect preset id (full_frame_16_9, scope_239, flat_185, vertical_9_16, imax_143)")}};
			tools.append(MakeToolDef("apply_lens_preset", "Apply a cinema prime lens and/or cinema aspect ratio preset to a camera.", p, {"camera_save_id"}));
		}
		{
			QJsonObject p{{"save_ids", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Non-audio timeline save_ids to shift"}}},
				{"start_frame", MakeProp("integer", "Inclusive range start frame")},
				{"end_frame", MakeProp("integer", "Inclusive range end frame")},
				{"delta_frames", MakeProp("integer", "Signed frame offset to shift matching keyframes")}};
			tools.append(MakeToolDef("shift_keyframes", "Shift all keyframes within [start_frame, end_frame] across listed timelines by delta_frames in one native undo action.", p, {"save_ids", "start_frame", "end_frame", "delta_frames"}));
		}
		{
			QJsonObject p{{"save_ids", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Timeline save_ids to align or distribute (2 or more for distribute)"}}},
				{"axis", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"x", "y", "z"}}}},
				{"mode", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"min", "center", "max", "distribute", "ground"}}}}};
			tools.append(MakeToolDef("align_timelines", "Align or evenly distribute timelines along X/Y/Z or snap to ground (Y=0) at the current frame.", p, {"save_ids", "axis", "mode"}));
		}
		{
			QJsonObject p{{"resource_save_id", MakeProp("string", "Ready sound resource save_id")},
				{"threshold", QJsonObject{{"type", "number"}, {"minimum", 0.05}, {"maximum", 0.99}, {"default", 0.55}, {"description", "Normalized peak amplitude threshold"}}},
				{"min_gap_frames", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 600}, {"default", 12}, {"description", "Minimum frames between detected markers"}}},
				{"offset_frame", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"default", 0}, {"description", "Timeline start frame of the audio clip"}}},
				{"prefix", QJsonObject{{"type", "string"}, {"default", "Beat"}, {"description", "Marker name prefix"}}},
				{"max_markers", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 128}, {"default", 32}}}};
			tools.append(MakeToolDef("sync_markers_to_audio_peaks", "Analyze a decoded audio resource's waveform peaks and create synchronized native timeline cue markers.", p, {"resource_save_id"}));
		}
		{
			QJsonObject p{{"camera_save_id", MakeProp("string", "Optional camera save_id")},
				{"output_path", MakeProp("string", "Optional output file or directory path to verify writability")},
				{"start_frame", MakeProp("integer", "Optional start frame")},
				{"end_frame", MakeProp("integer", "Optional end frame")}};
			tools.append(MakeToolDef("render_preflight", "Run a pre-render health check covering active camera, resolution, frame range, missing/unready resources, samples, and output writability.", p));
		}
		{
			tools.append(MakeToolDef("introspect_capabilities", "Return typed metadata for object types, material graph V1-V10 ops, camera effects, modifiers, renderers, presets, and editor limits.", QJsonObject{}));
		}
		{
			QJsonObject p{{"max_objects", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 500}, {"default", 100}}}};
			tools.append(MakeToolDef("get_scene_snapshot", "Return a compact, token-efficient summary of the scene: cameras, lights, shapes, characters, audio tracks, markers, missing assets, and timeline state.", p));
		}
		{
			QJsonObject stepProps{{"tool", MakeProp("string", "MCP tool name")}, {"arguments", MakeProp("object", "Tool arguments object")}};
			QJsonObject p{{"steps", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 64},
				{"items", QJsonObject{{"type", "object"}, {"properties", stepProps}, {"required", QJsonArray{"tool"}}}}}},
				{"rollback_on_error", QJsonObject{{"type", "boolean"}, {"default", true}, {"description", "Automatically undo committed history steps if any step fails"}}}};
			tools.append(MakeToolDef("batch_execute", "Execute a sequence of MCP tool calls with automatic native history rollback on error.", p, {"steps"}));
		}
		{
			QJsonObject p;
			p["image_path"] = MakeProp("string", "Optional absolute path to an equirectangular/HDRI sky image to import and bind");
			p["rotation"] = MakeProp("number", "Sky/HDRI background rotation in degrees");
			p["ambient_color"] = MakeProp("string", "Ambient light color #RRGGBB");
			p["fog_show"] = MakeProp("boolean", "Enable atmospheric fog");
			p["fog_color"] = MakeProp("string", "Fog color #RRGGBB");
			p["fog_distance"] = MakeProp("number", "Fog distance");
			p["fog_size"] = MakeProp("number", "Fog thickness/size");
			p["indirect_lighting"] = MakeProp("boolean", "Enable Realistic indirect lighting / GI");
			p["indirect_bounces"] = MakeProp("integer", "Indirect lighting bounce count");
			tools.append(MakeToolDef("configure_hdri_environment", "Configure HDRI/sky background image, ambient lighting, atmospheric fog, and indirect lighting in one call.", p));
		}
		{
			QJsonObject p{{"source_save_id", MakeProp("string", "Source character/rig root timeline save_id")},
				{"target_save_id", MakeProp("string", "Target character/rig root timeline save_id")}};
			tools.append(MakeToolDef("retarget_pose", "Retarget current bone rotations/bends from a source rig to a target rig by matching normalized bone names, returning matched and unmatched bones.", p, {"source_save_id", "target_save_id"}));
		}
		{
			QJsonObject p{{"save_id", MakeProp("string", "Animated timeline save_id")},
				{"start_frame", MakeProp("integer", "Inclusive start frame")},
				{"end_frame", MakeProp("integer", "Inclusive end frame")},
				{"transition", QJsonObject{{"type", "string"}, {"default", "easeinoutquad"}, {"description", "Smooth transition curve name (e.g. easeinoutquad, easeinoutcubic, easeinoutsine)"}}}};
			tools.append(MakeToolDef("smooth_keyframes", "Apply smooth easing transitions across all keyframes in [start_frame, end_frame] on a timeline.", p, {"save_id", "start_frame", "end_frame"}));
		}
		{
			QJsonObject p;
			p["save_ids"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 32}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Timeline save_ids to sample in world space (including parented objects and rig bones)"}};
			p["frames"] = QJsonObject{{"type", "array"}, {"minItems", 2}, {"maxItems", 128}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Explicit sorted frames to sample (alternative to start_frame/end_frame/step)"}};
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["step"] = QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"default", 1}};
			p["speed_spike_threshold"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 200}};
			p["jerk_spike_threshold"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 5000}};
			p["check_foot_slide"] = QJsonObject{{"type", "boolean"}, {"default", false}};
			p["ground_z"] = QJsonObject{{"type", "number"}, {"default", 0}};
			p["contact_tolerance"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 0.5}};
			p["foot_slide_threshold"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 0.25}};
			tools.append(MakeToolDef("sample_timeline_motion", "Read-only multiframe world-space evaluator returning trajectories, speed/acceleration/jerk metrics, discontinuity spikes, and foot-sliding diagnostics without changing marker or project state.", p, {"save_ids"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Optional default camera save_id");
			p["frames"] = QJsonObject{{"type", "array"}, {"minItems", 2}, {"maxItems", 16}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Timeline frames to render into the contact sheet grid"}};
			p["columns"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 8}, {"default", 4}};
			p["tile_width"] = QJsonObject{{"type", "integer"}, {"minimum", 64}, {"maximum", 640}, {"default", 240}};
			p["tile_height"] = QJsonObject{{"type", "integer"}, {"minimum", 64}, {"maximum", 360}, {"default", 135}};
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"quick", "standard", "realistic"}}, {"default", "standard"}};
			p["samples"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 64}, {"default", 2}};
			p["save_path"] = MakeProp("string", "Optional absolute PNG path to save the stitched contact sheet");
			tools.append(MakeToolDef("render_contact_sheet", "Render multiple frames into a stitched PNG contact sheet grid with per-tile SHA-256, mean luma, and frame-to-frame motion delta.", p, {"frames"}));
		}
		{
			QJsonObject p;
			p["action"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"save", "list", "restore", "delete"}}};
			p["name"] = MakeProp("string", "Checkpoint name (1-64 chars, letters/digits/underscore/hyphen) for save, restore, or delete");
			tools.append(MakeToolDef("project_checkpoint", "Save, list, restore, or delete verified named project checkpoints under <project_folder>/.checkpoints without overwriting the active project on save.", p, {"action"}));
		}
		{
			tools.append(MakeToolDef("list_motion_presets", "List built-in parameterized character locomotion and action presets (including reference Walk and Run cycles, idle, turn, reach, jump).", QJsonObject{}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Character or rig root timeline save_id");
			p["preset_id"] = MakeProp("string", "Motion preset id from list_motion_presets (walk, run, idle, turn, reach, jump)");
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 0}};
			p["cycles"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 32}, {"default", 1}};
			p["speed_scale"] = QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"maximum", 4}, {"default", 1}};
			p["amplitude_scale"] = QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 3}, {"default", 1}};
			p["apply_root_stride"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Also keyframe root forward movement matching the preset stride per cycle"}};
			tools.append(MakeToolDef("apply_motion_preset", "Apply a built-in locomotion/action cycle (walk, run, idle, turn, reach, jump) to a character rig with configurable cycles, speed, amplitude, and optional root stride.", p, {"save_id", "preset_id"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera timeline save_id");
			p["target_save_id"] = MakeProp("string", "Target timeline save_id to test for ray-AABB occlusion");
			p["half_extents"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional [hx, hy, hz] target half extents (default [6, 6, 16])"}};
			tools.append(MakeToolDef("check_camera_visibility", "Test world-space ray-AABB occlusion between a camera and a target subject against other visible scene objects.", p, {"camera_save_id", "target_save_id"}));
		}
		{
			QJsonObject p;
			p["subject_a_save_id"] = MakeProp("string", "First subject/character save_id defining the 180-degree line of action");
			p["subject_b_save_id"] = MakeProp("string", "Second subject/character save_id defining the 180-degree line of action");
			p["camera_a_save_id"] = MakeProp("string", "Shot A camera save_id");
			p["camera_b_save_id"] = MakeProp("string", "Shot B camera save_id");
			tools.append(MakeToolDef("check_shot_continuity", "Check 180-degree axis and camera angle continuity between two shots of two subjects.", p, {"subject_a_save_id", "subject_b_save_id", "camera_a_save_id", "camera_b_save_id"}));
		}
		{
			QJsonObject p;
			p["action"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"get", "set", "add_shot", "update_shot_status"}}};
			p["manifest"] = QJsonObject{{"type", "object"}, {"description", "Complete version 1 production manifest for action=set"}};
			p["shot"] = QJsonObject{{"type", "object"}, {"description", "Shot object (id, frame_start, frame_end, ...) for action=add_shot"}};
			p["shot_id"] = MakeProp("string", "Shot id for action=update_shot_status");
			p["review_status"] = MakeProp("string", "New review status (draft, review, approved, needs_fix) for action=update_shot_status");
			tools.append(MakeToolDef("production_manifest", "Read, write, or update the versioned production manifest (<project_folder>/production_manifest.json) tracking story beats, shots, and review status.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Shape timeline save_id with a committed material graph");
			p["target"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"glsl", "hlsl", "both"}}, {"default", "both"}};
			p["verify_gpu"] = QJsonObject{{"type", "boolean"}, {"default", true}, {"description", "Compile the generated shader against the active OpenGL or D3D11 GPU driver to verify validity"}};
			tools.append(MakeToolDef("compile_shader_graph_ir", "Compile a shape timeline's validated V1-V10 material graph into typed GLSL 330 and/or HLSL SM5 shader functions and optionally verify compilation on the live GPU driver.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_ids"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Optional subset of timeline save_ids to inspect (defaults to entire scene)"}};
			tools.append(MakeToolDef("validate_rig_dag", "Validate parent, IK target/pole, look-at, and path constraint dependencies as an acyclic DAG and return topological evaluation order.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id to receive secondary damped spring keyframes");
			p["target_save_id"] = MakeProp("string", "Optional driver timeline save_id (defaults to parent timeline or save_id itself)");
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["step"] = QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"default", 1.0}};
			p["stiffness"] = QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"default", 40.0}};
			p["damping"] = QJsonObject{{"type", "number"}, {"minimum", 0.0}, {"default", 6.0}};
			p["gravity"] = QJsonObject{{"type", "number"}, {"default", -9.8}};
			p["substeps"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 32}, {"default", 4}};
			p["mode"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"position", "rotation_lag"}}, {"default", "position"}};
			p["gain"] = QJsonObject{{"type", "number"}, {"default", 1.5}, {"description", "Rotation lag degrees per world unit offset when mode=rotation_lag"}};
			tools.append(MakeToolDef("apply_spring_dynamics", "Simulate deterministic damped spring secondary motion (capes, hair, props) over a frame range and bake keyframes with full undo/redo.", p, {"save_id", "start_frame", "end_frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Foot or IK target timeline save_id to lock to the ground plane");
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["step"] = QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"default", 1.0}};
			p["ground_z"] = QJsonObject{{"type", "number"}, {"default", 0.0}, {"description", "World ground height Z (overridden if ground_save_id is set)"}};
			p["ground_save_id"] = MakeProp("string", "Optional floor object save_id whose top surface provides ground Z");
			p["foot_offset"] = QJsonObject{{"type", "number"}, {"default", 0.0}, {"description", "Vertical offset added to ground_z"}};
			p["blend_frames"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 0.0}, {"description", "Optional smooth ease-in/out frames at lock boundaries"}};
			tools.append(MakeToolDef("lock_foot_contact", "Lock a foot or IK target timeline to a ground plane over [start_frame, end_frame] to eliminate foot sliding.", p, {"save_id", "start_frame", "end_frame"}));
		}
		{
			QJsonObject p;
			p["save_ids"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Subject timeline save_ids to audit"}};
			p["obstacle_save_ids"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}, {"description", "Optional obstacle timeline save_ids (if omitted, tests pairs within save_ids)"}};
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}};
			p["step"] = QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"default", 1.0}};
			p["half_extent"] = QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"default", 8.0}, {"description", "Base proxy AABB half-extent in world units scaled by object scale"}};
			tools.append(MakeToolDef("analyze_motion_clearance", "Read-only multiframe AABB interpenetration and clearance detector across subject and obstacle timelines.", p, {"save_ids", "start_frame", "end_frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Audio track timeline save_id");
			p["fade_in_seconds"] = QJsonObject{{"type", "number"}, {"minimum", 0.0}, {"description", "Optional fade-in duration in seconds"}};
			p["fade_out_seconds"] = QJsonObject{{"type", "number"}, {"minimum", 0.0}, {"description", "Optional fade-out duration in seconds"}};
			p["pan"] = QJsonObject{{"type", "number"}, {"minimum", -1.0}, {"maximum", 1.0}, {"description", "Optional stereo pan (-1 left, 0 center, +1 right)"}};
			p["fade_curve"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"linear", "equal_power", "s_curve"}}, {"description", "Optional fade curve shape"}};
			tools.append(MakeToolDef("configure_audio_envelope", "Get or set native audio track fade-in, fade-out, fade curve, and stereo pan applied during movie audio mixing.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["light_save_id"] = MakeProp("string", "Optional light timeline save_id to read position and strength from");
			p["emitter_radius"] = QJsonObject{{"type", "number"}, {"minimum", 0.01}, {"default", 4.0}};
			p["radiance"] = QJsonObject{{"type", "number"}, {"minimum", 0.0}, {"default", 1.0}};
			p["surface_pos"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Target surface [x, y, z]"}};
			p["surface_normal"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Unit surface normal [nx, ny, nz]"}};
			p["volume_box"] = QJsonObject{{"type", "object"}, {"description", "Optional local volume {min:[x,y,z], max:[x,y,z], sigma_a, sigma_s, anisotropy_g, steps}"}};
			p["ray_origin"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional ray origin [x, y, z] for local volume raymarch"}};
			p["ray_dir"] = QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional ray direction [dx, dy, dz]"}};
			p["ray_distance"] = QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"default", 100.0}};
			tools.append(MakeToolDef("evaluate_physical_lighting", "Read-only physical area emitter irradiance, penumbra half-angle, and local linear-space volume raymarch evaluator.", p));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id (defaults to active or first camera)");
			p["chunk_radius"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 64}, {"default", 16}};
			p["lod0_dist"] = QJsonObject{{"type", "number"}, {"minimum", 16.0}, {"default", 128.0}};
			p["lod1_dist"] = QJsonObject{{"type", "number"}, {"minimum", 32.0}, {"default", 256.0}};
			p["lod2_dist"] = QJsonObject{{"type", "number"}, {"minimum", 64.0}, {"default", 512.0}};
			p["max_render_dist"] = QJsonObject{{"type", "number"}, {"minimum", 64.0}, {"default", 1024.0}};
			p["max_active_chunks"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 4096}, {"default", 512}};
			tools.append(MakeToolDef("plan_world_streaming", "Compute deterministic frustum culling and multi-tier LOD streaming plan for large worlds from the active camera.", p));
		}
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "Action: new, save, save_as, open, list_presets");
			p["path"] = MakeProp("string", "File path for open/save");
			p["name"] = MakeProp("string", "Optional project name for new or save_as");
			p["folder"] = MakeProp("string", "Project folder for new or new destination folder for save_as");
			tools.append(MakeToolDef("project_action", "Create, open, or save a .miproject or list available render presets.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["save_path"] = MakeProp("string", "Optional PNG file path to also save screenshot on disk");
			tools.append(MakeToolDef("capture_viewport", "Capture the live Mine-imator editor window as a PNG image.", p));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id (defaults to active timeline_camera or first camera)");
			p["frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "Optional timeline frame (defaults to current timeline_marker)"}};
			p["width"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxWidth}, {"default", 960}};
			p["height"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxHeight}, {"default", 540}};
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"quick","standard","realistic"}}, {"default", "realistic"}};
			p["samples"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxSamples}, {"description", "Temporary sample override effective for Realistic; other renderers use one pass"}};
			p["remove_background"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Render with transparent background alpha channel"}};
			p["save_path"] = MakeProp("string", "Optional PNG file path to save the rendered frame on disk");
			p["profile"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Return preview stage wall times in milliseconds"}};
			p["camera_scale"] = QJsonObject{{"type", "number"}, {"minimum", 0.125}, {"maximum", 1}, {"description", "Render at a fraction of the evaluated camera resolution at the requested frame. Cannot combine with width or height."}};
			p["tone_histogram"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Analyze actual output PNG RGB and Rec.709 luma code histograms, alpha coverage and endpoint counts. Fully transparent pixels excluded from RGB/luma."}};
			p["scopes"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Return Rec.709 waveform columns and vectorscope chroma/hue-sector/skin-tone analysis for the rendered frame."}};
			p["lut_path"] = MakeProp("string", "Optional absolute path to a 1D or 3D .cube LUT file to apply to the rendered frame.");
			p["lut_intensity"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"default", 1}, {"description", "Blend intensity for lut_path (0 to 1)."}};
			p["region"] = QJsonObject{{"type", "array"}, {"minItems", 4}, {"maxItems", 4}, {"items", QJsonObject{{"type", "number"}}}, {"description", "Optional normalized crop region [x, y, w, h] in [0,1] for sub-region preview inspection."}};
			p["render_pass"] = QJsonObject{{"type", "string"}, {"default", "combined"}, {"enum", QJsonArray{"combined", "depth", "normal", "material", "diffuse", "specular", "ao", "shadows", "indirect", "reflections", "fog", "mask", "glow", "subsurface", "emissive", "roughness", "metallic", "fresnel", "ssao_mask", "bloom_threshold", "bloom_blur"}}, {"description", "Native GPU render pass to output (effective in Standard and Realistic renderers)."}};
			p["selective_hsl"] = QJsonObject{{"type", "object"}, {"description", "Optional selective HSL color grade: target_hue_deg, hue_width_deg, feather_deg, hue_shift_deg, saturation_mul, lightness_add."}};
			p["denoise"] = QJsonObject{{"type", "object"}, {"description", "Optional edge-preserving bilateral denoiser: strength (0..1), radius (1..4), color_sigma (0.01..1)."}};
			p["fast_png"] = QJsonObject{{"type", "boolean"}, {"default", false}, {"description", "Use faster lossless PNG compression (level 1) for 2-3x faster 1080p/4K previews."}};
			p["exr_path"] = MakeProp("string", "Optional absolute .exr path to also save a linear Float32 RGBA OpenEXR file.");
			tools.append(MakeToolDef("render_camera_frame", "Render a single frame directly through the scene camera (with optional transparent background) and return it as a PNG image.", p));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id");
			p["output_directory"] = MakeProp("string", "Absolute output directory for pass PNGs");
			p["prefix"] = QJsonObject{{"type", "string"}, {"default", "pass"}, {"description", "Filename prefix (<prefix>_<pass>.png)"}};
			p["passes"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 16}, {"items", QJsonObject{{"type", "string"}}}, {"description", "List of GPU render pass names (e.g. combined, depth, normal, shadows, ao, mask, emissive)"}};
			p["frame"] = MakeProp("number", "Timeline frame");
			p["width"] = MakeProp("integer", "Render width");
			p["height"] = MakeProp("integer", "Render height");
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"standard", "realistic"}}, {"default", "realistic"}};
			p["samples"] = MakeProp("integer", "Optional Realistic sample count");
			tools.append(MakeToolDef("export_render_passes", "Render and save separate GPU render pass PNG files (beauty/combined, depth, normal, shadows, ao, mask, emissive, etc.) for compositing.", p, {"output_directory", "passes"}));
		}
		{
			QJsonObject p;
			tools.append(MakeToolDef("get_composition_guide", "Read the project's viewport-only composition guide and both editor view grid toggles.", p));
			QJsonObject mode = MakeProp("string", "Shared project composition guide mode");
			mode["enum"] = QJsonArray{"ruleofthirds", "radial", "triangle", "circular", "center", "safe_area", "cinema"};
			p["mode"] = mode;
			p["main_enabled"] = MakeProp("boolean", "Show the guide in the main editor view");
			p["second_enabled"] = MakeProp("boolean", "Show the guide in the second editor view");
			tools.append(MakeToolDef("set_composition_guide", "Set viewport-only guides; safe_area draws 90 and 80 percent frames, cinema fits 2.39:1. Mode is saved in the project; visibility follows existing editor preferences. Exports are unchanged.", p));
		}
		{
			QJsonObject p;
			tools.append(MakeToolDef("get_environment", "Get all environment/sky/lighting/fog/ground/godray/wind settings.", p));
		}
		{
			QJsonObject p;
			p["sky_time"] = MakeProp("number", "Sky time angle in degrees (0 noon, 90 sunset, 180 midnight, 270 sunrise)");
			p["sky_rotation"] = MakeProp("number", "Sky horizontal rotation in degrees");
			p["sunlight_strength"] = MakeProp("number", "Sunlight intensity (0..5)");
			p["sunlight_volume_strength"] = MakeProp("number", "Volumetric sunlight strength");
			p["sunlight_specular_strength"] = MakeProp("number", "Specular sunlight strength");
			p["sunlight_angle"] = MakeProp("number", "Sunlight softness angle");
			p["twilight"] = MakeProp("boolean", "Enable twilight tinting");
			p["sky_clouds_show"] = MakeProp("boolean", "Show clouds");
			p["sky_clouds_speed"] = MakeProp("number", "Cloud drift speed");
			p["ground_show"] = MakeProp("boolean", "Show Minecraft ground plane");
			p["sky_color"] = MakeProp("string", "Day sky hex color (#RRGGBB)");
			p["sky_clouds_color"] = MakeProp("string", "Cloud hex color (#RRGGBB)");
			p["sunlight_color"] = MakeProp("string", "Sunlight hex color (#RRGGBB)");
			p["ambient_color"] = MakeProp("string", "Ambient light hex color (#RRGGBB)");
			p["night_sky_color"] = MakeProp("string", "Night sky hex color (#RRGGBB)");
			p["night_sky_clouds_color"] = MakeProp("string", "Night cloud hex color (#RRGGBB)");
			p["night_sky_stars_color"] = MakeProp("string", "Night star hex color (#RRGGBB)");
			p["night_color"] = MakeProp("string", "Night ambient hex color (#RRGGBB)");
			p["fog_show"] = MakeProp("boolean", "Enable distance fog");
			p["fog_sky"] = MakeProp("boolean", "Apply fog to sky");
			p["fog_color_custom"] = MakeProp("boolean", "Use custom fog color");
			p["fog_color"] = MakeProp("string", "Fog hex color (#RRGGBB)");
			p["fog_custom_object_color"] = MakeProp("boolean", "Use custom object fog color");
			p["fog_object_color"] = MakeProp("string", "Object fog hex color (#RRGGBB)");
			p["fog_distance"] = MakeProp("number", "Fog start distance");
			p["fog_size"] = MakeProp("number", "Fog falloff size");
			p["fog_height"] = MakeProp("number", "Fog height");
			p["wind"] = MakeProp("boolean", "Enable foliage/cloth wind");
			p["wind_speed"] = MakeProp("number", "Wind speed");
			p["wind_strength"] = MakeProp("number", "Wind strength");
			p["brightness"] = MakeProp("number", "Global environment brightness");
			p["godray_show"] = MakeProp("boolean", "Enable volumetric godrays");
			p["godray_strength"] = MakeProp("number", "Godray strength");
			p["godray_density"] = MakeProp("number", "Godray density");
			tools.append(MakeToolDef("set_environment", "Configure sky time (day/sunset/night), fog, ground visibility, clouds, ambient/sunlight colors, wind, and godrays.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Camera timeline save_id");
			p["camera_save_id"] = MakeProp("string", "Camera timeline save_id");
			p["camera_name"] = MakeProp("string", "Camera timeline display name");
			p["pos"] = MakeArrayProp("number", "Optional camera position [x, y, z] to set before aiming", 3);
			p["target"] = MakeArrayProp("number", "Target world position [x, y, z] to look at", 3);
			p["target_save_id"] = MakeProp("string", "Optional timeline save_id to aim at (uses its world_pos)");
			p["target_offset"] = MakeArrayProp("number", "Optional [dx, dy, dz] offset added to target_save_id world_pos (e.g. [0, 0, 18] for character head)", 3);
			p["frame"] = MakeProp("integer", "Optional frame to keyframe the camera position and rotation");
			p["transition"] = MakeProp("string", "Optional easing transition (e.g. easeinoutcubic)");
			tools.append(MakeToolDef("camera_look_at", "Aim an unparented camera at a world coordinate [x,y,z] or another timeline's world_pos.", p));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["target_save_ids"] = MakeArrayProp("string", "1 to 32 distinct spatial timeline pivots");
			p["width"] = MakeProp("integer", "Optional export width, with height");
			p["height"] = MakeProp("integer", "Optional export height, with width");
			p["fit_fraction"] = MakeProp("number", "Optional centered frame fraction 0.1 to 1 for a tight native lens recommendation (pivots only)");
			tools.append(MakeToolDef("get_camera_framing", "Project evaluated world pivots into the camera's unshaken perspective at the current paused marker. Returns top-left normalized coordinates, optical depth, clip/frame status and 90/80 percent safe areas. Optional export aspect and read-only tightest lens fit within a centered fraction; no geometry bounds, render, occlusion or post-effect prediction.", p, {"camera_save_id", "target_save_ids"}));
		}
		{
			tools.append(MakeToolDef("get_video_templates", "List native resolution templates shared by project and camera menus, with MCP export dimension support.", QJsonObject{}));
			QJsonObject p;
			p["preset"] = MakeProp("string", "Native template id from get_video_templates; use_project is camera-only");
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id; omit for project resolution");
			p["frame"] = MakeProp("integer", "Required existing camera keyframe when camera_save_id is provided");
			tools.append(MakeToolDef("set_video_template", "Apply a native project or camera resolution template in one undo action. Camera use_project preserves stored custom dimensions; selection and other key values are unchanged.", p, {"preset"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing direct light-management effect keyframe");
			tools.append(MakeToolDef("get_camera_exposure", "Read authored native exposure multiplier and equivalent stops from one direct camera light-management effect keyframe. Zero multiplier has no finite stops.", p, {"camera_save_id", "frame"}));
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"camera_save_id", p["camera_save_id"]}, {"frame", p["frame"]},
				{"stops", QJsonObject{{"type", "number"}, {"minimum", -8}, {"maximum", 8}}}}},
				{"required", QJsonArray{"camera_save_id", "frame", "stops"}}, {"additionalProperties", false}};
			QJsonObject targets{{"targets", QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}}}};
			tools.append(MakeToolDef("set_camera_exposure_keys", "Author exposure stops on existing direct light-management camera effect keys in one native undo action. Native multiplier is 2^stops rounded to five decimals; no gamma, tone mapper, visibility or selection changes.", targets, {"targets"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing direct depth-of-field effect keyframe");
			p["depth"] = MakeProp("number", "Native focus depth in scene units");
			p["range"] = MakeProp("number", "Native nonnegative focus range");
			p["fade_size"] = MakeProp("number", "Native nonnegative focus transition size");
			p["blur_size"] = MakeProp("number", "Native blur fraction 0 to 0.1");
			p["blur_ratio"] = MakeProp("number", "Native signed blur ratio -1 to 1");
			p["blades"] = MakeProp("integer", "Native blade count 0 to 16; 0 circular");
			p["blade_angle"] = MakeProp("number", "Native blade rotation in degrees");
			p["blade_stretch"] = MakeProp("number", "Native blade stretch -1 to 1");
			tools.append(MakeToolDef("configure_camera_dof", "Read or edit authored native focus depth, range, blur and bokeh aperture properties on one direct depth-of-field camera effect keyframe. One undo action for changes; no physical f-stop claim.", p, {"camera_save_id", "frame"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing direct bloom effect keyframe");
			p["radius"] = MakeProp("number", "Native bloom radius multiplier");
			p["intensity"] = MakeProp("number", "Native bloom intensity multiplier");
			p["threshold"] = MakeProp("number", "Native highlight threshold");
			p["transition"] = MakeProp("number", "Native highlight threshold transition");
			p["ratio"] = MakeProp("number", "Native bloom ratio 0 to 1");
			p["tint"] = MakeProp("string", "Native RGB bloom blend color #RRGGBB");
			tools.append(MakeToolDef("configure_camera_bloom", "Read or edit native highlight bloom radius, intensity, threshold, transition, ratio and tint on one direct camera bloom keyframe, as one undo action.", p, {"camera_save_id", "frame"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing direct color-correction effect keyframe");
			p["contrast"] = MakeProp("number", "Native nonnegative contrast");
			p["brightness"] = MakeProp("number", "Native signed brightness");
			p["saturation"] = MakeProp("number", "Native saturation multiplier");
			p["vibrance"] = MakeProp("number", "Native nonnegative vibrance");
			p["color_burn"] = MakeProp("string", "Native RGB color burn #RRGGBB");
			tools.append(MakeToolDef("configure_camera_grade", "Read or edit one camera-local color-correction effect keyframe in one undo action. Other cameras, project grade, exposure and tone mapper remain unchanged.", p, {"camera_save_id", "frame"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing keyframe to inspect; omit for current evaluated camera");
			p["sensor_height_mm"] = MakeProp("number", "Vertical sensor gate in mm, default 24");
			tools.append(MakeToolDef("get_camera_lens", "Read native vertical FOV, equivalent focal length and horizontal framing for the configured camera aspect.", p, {"camera_save_id"}));
		}
		{
			QJsonObject p;
			p["offset"] = MakeProp("integer", "Nonnegative offset into sorted authored frames; default 0");
			p["limit"] = MakeProp("integer", "Page size 1 to 32; default 32");
			tools.append(MakeToolDef("get_camera_cut_sheet", "List sorted authored camera keyframe positions, missing aligned keys, exclusive or ambiguous visibility, and native selection override at aligned frames. Read-only, no interpolation or evaluated cut ranges.", p));
		}
		{
			QJsonObject p;
			p["frame"] = MakeProp("integer", "Aligned existing camera keyframe");
			tools.append(MakeToolDef("get_camera_cut", "Inspect authored visibility at aligned existing keyframes of all root cameras and the native camera choice under current selection.", p, {"frame"}));
			p["camera_save_id"] = MakeProp("string", "Camera to make exclusively visible at the aligned keyframe");
			tools.append(MakeToolDef("set_camera_cut", "Author exclusive camera visibility at aligned existing keyframes on every unlocked, non-hidden root camera. One undo action; preserve selection and all other values. Native selected-camera preview override remains.", p, {"camera_save_id", "frame"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["frame"] = MakeProp("integer", "Existing camera keyframe");
			p["focal_length_mm"] = MakeProp("number", "Positive focal length in mm (e.g. 24, 35, 50, 85, 135)");
			p["sensor_height_mm"] = MakeProp("number", "Vertical sensor gate in mm, default 24");
			tools.append(MakeToolDef("set_camera_lens", "Convert a focal length and sensor gate to native vertical FOV at an existing camera keyframe, in one native undo action.", p, {"camera_save_id", "frame", "focal_length_mm"}));
		}
		{
			QJsonObject p;
			QJsonObject item{{"type", "object"}, {"properties", QJsonObject{
				{"camera_save_id", MakeProp("string", "Camera save_id")},
				{"frame", MakeProp("integer", "Existing camera keyframe")},
				{"focal_length_mm", MakeProp("number", "Positive focal length in mm")},
				{"sensor_height_mm", MakeProp("number", "Vertical gate in mm, default 24")}}},
				{"required", QJsonArray{"camera_save_id", "frame", "focal_length_mm"}}, {"additionalProperties", false}};
			p["targets"] = QJsonObject{{"type", "array"}, {"items", item}, {"minItems", 1}, {"maxItems", MaxKeyframeBatch}};
			tools.append(MakeToolDef("set_camera_lens_keys", "Author focal lengths across existing camera keyframes in one native undo action. Preserves selection, marker, other channels and keyframe curves.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera save_id");
			p["target_save_id"] = MakeProp("string", "Spatial timeline whose world pivot will be focused");
			tools.append(MakeToolDef("get_camera_focus_target", "Preview optical-axis depth at the current paused marker, using one active camera-local DOF effect with an existing keyframe and no camera shake.", p, {"camera_save_id", "target_save_id"}));
			tools.append(MakeToolDef("set_camera_focus_target", "Set the existing DOF depth keyframe at the current paused marker to the target pivot's native rounded optical depth; one undo action, no tracking constraint.", p, {"camera_save_id", "target_save_id"}));
		}
		{
			QJsonObject p;
			p["path"] = MakeProp("string", "Absolute file path to import (.png, .schem, .schematic, .mimodel, .ogg, .mp3, .wav, .ttf, .zip)");
			p["type"] = MakeProp("string", "Resource type: skin, texture, schematic, model, sound, font, pack");
			tools.append(MakeToolDef("import_asset", "Import an external asset (skin, texture, schematic, model, audio, font, resource pack) into the project.", p, {"path", "type"}));
		}
		{
			QJsonObject p;
			p["path"] = MakeProp("string", "Absolute path to .miobject, .miparticles, .mimodel, .schem, .schematic, .nbt, or .zip asset");
			tools.append(MakeToolDef("import_asset_to_scene", "Import and instantiate a .miobject rig, .miparticles preset, .mimodel, or .schem/.schematic directly into the scene, returning all created timelines.", p, {"path"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Root timeline save_id containing the complete rig");
			p["output_path"] = MakeProp("string", "Absolute path to a new .miobject file");
			p["include_resources"] = MakeProp("boolean", "Package local textures, skins and supported .mimodel assets in a new dedicated directory (default false)");
			tools.append(MakeToolDef("export_rig", "Save a closed root hierarchy in native .miobject format. Optionally package local textures, skins and supported .mimodel assets; output directory must then be new. No overwrite or scene selection changes.", p, {"save_id", "output_path"}));
		}
		{
			QJsonObject p;
			p["world_path"] = MakeProp("string", "Absolute path to the local Minecraft world folder containing level.dat");
			p["dimension"] = MakeProp("string", "overworld, the_nether or the_end");
			p["start"] = MakeArrayProp("integer", "Inclusive Minecraft block coordinate [x,y,z]", 3);
			p["end"] = MakeArrayProp("integer", "Exclusive Minecraft block coordinate [x,y,z]", 3);
			p["output_path"] = MakeProp("string", "Absolute path to a new .schem or legacy .schematic file");
			tools.append(MakeToolDef("export_world_schematic", "Export a bounded unfiltered selection from a local Minecraft world while the editor is idle. Does not open the preview or change the scene; use import_asset_to_scene to import the output.", p, {"world_path","dimension","start","end","output_path"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Target timeline save_id");
			p["resource_save_id"] = MakeProp("string", "Imported resource save_id (from import_asset or list_resources)");
			p["slot"] = MakeProp("string", "Target slot: skin, texture, material, normal, font, or sound");
			p["frame"] = MakeProp("number", "Optional frame (used when slot='sound' on an audio_track timeline)");
			tools.append(MakeToolDef("bind_resource", "Bind an already-imported resource (skin, texture, material, normal, font, or sound) to an existing timeline/template.", p, {"save_id", "resource_save_id", "slot"}));
		}
		{
			QJsonObject p;
			p["resource_save_id"] = MakeProp("string", "Imported, ready sound resource save_id");
			p["offset"] = MakeProp("integer", "First native peak bucket (default 0)");
			p["limit"] = MakeProp("integer", "Maximum peak buckets, 1 to 1024 (default 256)");
			tools.append(MakeToolDef("get_audio_waveform", "Inspect decoded sound duration and paginated native stereo min/max waveform buckets. Does not re-decode or edit audio.", p, {"resource_save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Audio track timeline save_id");
			p["frame"] = MakeProp("number", "Nonnegative start frame, default current marker");
			p["samples"] = MakeProp("integer", "Output samples to meter, 1 to 4096, default 1024");
			tools.append(MakeToolDef("get_audio_track_meter", "Measure stereo peak and RMS levels of overlapping native audio clips over an output sample window, after clip gains and mixer clamp, before spatial processing. No playback, decoding or scene edits.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Audio track save_id");
			tools.append(MakeToolDef("get_audio_spatial", "Read native spatial audio settings and current paused camera-relative gain and pan, before clip gain. No playback or render.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["property"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"enabled", "radius", "falloff"}}};
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
					{"save_id", MakeProp("string", "Audio track save_id")},
					{"value", QJsonObject{{"description", "Boolean enabled or native radius/falloff number"}, {"type", QJsonArray{"boolean", "number"}}}}}},
					{"required", QJsonArray{"save_id", "value"}}, {"additionalProperties", false}}}};
			tools.append(MakeToolDef("set_audio_spatial", "Set one native spatial audio property on explicit tracks in one undo action. Radius uses world units; falloff is 0.01 to 16.", p, {"property", "targets"}));
		}
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "list, create, move, edit or delete");
			p["marker_save_id"] = MakeProp("string", "Existing native marker save_id for move, edit or delete");
			p["frame"] = MakeProp("integer", "Nonnegative cue frame for create or move");
			p["name"] = MakeProp("string", "Cue label for create or edit");
			p["color_index"] = MakeProp("integer", "Native marker accent index");
			p["offset"] = MakeProp("integer", "List page offset, default 0");
			p["limit"] = MakeProp("integer", "List page size, 1 to 256, default 128");
			tools.append(MakeToolDef("timeline_markers", "Read or edit native timeline cue markers. Markers persist in the existing project format, are ordered by frame and provide exact project-tempo seconds. Each edit is one native undo action.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Optional audio track timeline save_id");
			p["start_frame"] = MakeProp("number", "Start of half-open query interval, paired with end_frame");
			p["end_frame"] = MakeProp("number", "Exclusive end of query interval");
			p["offset"] = MakeProp("integer", "First matching clip, default 0");
			p["limit"] = MakeProp("integer", "Clip page size, 1 to 256, default 128");
			tools.append(MakeToolDef("list_audio_clips", "Read native audio keyframes across tracks or within one track, including clip timing, source readiness and gain. Range returns resolved overlapping clips and unresolved starts in the interval. Pages follow native track and keyframe order.", p));
		}
		{
			QJsonObject p;
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"description", "Distinct existing audio clip identifiers and linear gains."},
				{"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
					{"save_id", MakeProp("string", "Audio track save_id")}, {"frame", MakeProp("integer", "Audio keyframe")},
					{"volume", MakeProp("number", "Linear gain, 0 to 1")}}},
					{"required", QJsonArray{"save_id", "frame", "volume"}}, {"additionalProperties", false}}}};
			tools.append(MakeToolDef("set_audio_clip_gains", "Set gains on existing audio clips across tracks using one native undo action.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
					{"save_id", MakeProp("string", "Audio track save_id")}, {"frame", MakeProp("integer", "Existing audio keyframe")},
					{"trim_start_seconds", MakeProp("number", "Nonnegative playback start offset")},
					{"tail_adjustment_seconds", MakeProp("number", "Signed tail adjustment; positive repeats")},
					{"duration_seconds", MakeProp("number", "Positive desired duration, alternative to tail adjustment")}}},
					{"required", QJsonArray{"save_id", "frame"}}, {"additionalProperties", false}}}};
			tools.append(MakeToolDef("set_audio_clip_ranges", "Trim or extend existing audio clips across tracks using one native undo action.", p, {"targets"}));
		}
		{
			QJsonObject p;
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
					{"save_id", MakeProp("string", "Audio track save_id")},
					{"frame", MakeProp("integer", "Existing audio clip start")},
					{"new_frame", MakeProp("integer", "New audio clip start")}}},
					{"required", QJsonArray{"save_id", "frame", "new_frame"}}, {"additionalProperties", false}}}};
			tools.append(MakeToolDef("move_audio_clips", "Move existing audio clips within their tracks in one native undo action. Reject occupied start positions; clip overlap is allowed.", p, {"targets"}));
		}
		{
			QJsonObject properties{{"save_id", MakeProp("string", "Animated non-audio timeline save_id")},
				{"frame", MakeProp("integer", "Existing keyframe")}, {"new_frame", MakeProp("integer", "Destination frame")}};
			QJsonObject p{{"targets", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"items", QJsonObject{{"type", "object"}, {"properties", properties},
					{"required", QJsonArray{"save_id", "frame", "new_frame"}}, {"additionalProperties", false}}}}}};
			tools.append(MakeToolDef("move_keyframes", "Move existing non-audio keyframes to explicit frames in one native undo action. Reject collisions; preserve key values, curves and selection.", p, {"targets"}));
			properties.remove("new_frame");
			p["targets"] = QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 256},
				{"items", QJsonObject{{"type", "object"}, {"properties", properties},
					{"required", QJsonArray{"save_id", "frame"}}, {"additionalProperties", false}}}};
			p["pivot"] = MakeProp("integer", "Nonnegative pivot frame");
			p["factor"] = MakeProp("number", "Positive time scale; destination is round(pivot + (frame-pivot)*factor)");
			tools.append(MakeToolDef("retime_keyframes", "Stretch or compress explicitly listed non-audio keyframes around a pivot, one native undo action. Reject out-of-range or rounded collisions; preserve key values and curves.", p, {"targets", "pivot", "factor"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Existing audio track timeline save_id");
			p["frame"] = MakeProp("integer", "Existing audio keyframe");
			p["resource_save_id"] = MakeProp("string", "Optional imported, ready sound resource save_id");
			p["volume"] = MakeProp("number", "Linear gain, 0 to 1");
			p["pitch"] = MakeProp("number", "Playback pitch, 0.5 to 2");
			p["trim_start_seconds"] = MakeProp("number", "Nonnegative start offset in playback seconds");
			p["tail_adjustment_seconds"] = MakeProp("number", "Signed adjustment to pitched source duration; positive repeats, negative trims");
			p["duration_seconds"] = MakeProp("number", "Positive desired clip duration; alternative to tail_adjustment_seconds");
			tools.append(MakeToolDef("configure_audio_clip", "Inspect or edit an existing audio keyframe, preserving native clip semantics, project persistence and one native history action. Create keyframes with add_keyframe first.", p, {"save_id", "frame"}));
		}
		{
			QJsonObject p;
			p["camera_save_id"] = MakeProp("string", "Camera timeline save_id");
			p["camera_name"] = MakeProp("string", "Camera timeline display name");
			tools.append(MakeToolDef("list_camera_effects", "List all camera effects attached to a camera with their save_id and effect type (inspect values via get_timeline, edit via set_timeline_values, or remove via delete_timeline).", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Parent timeline save_id");
			tools.append(MakeToolDef("list_modifiers", "List all modifiers attached to a timeline with their save_id and modifier type (inspect values via get_timeline, edit via set_timeline_values, or remove via delete_timeline).", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Limb/bodypart timeline save_id");
			p["ik_target_save_id"] = MakeProp("string", "Target timeline save_id for Inverse Kinematics (or 'none' to clear)");
			p["ik_blend"] = MakeProp("number", "IK blend strength (0..1)");
			p["ik_target_angle_save_id"] = MakeProp("string", "Optional pole/angle target timeline save_id (or 'none')");
			p["ik_pole_save_id"] = MakeProp("string", "Pole target save_id (alias of ik_target_angle_save_id)");
			p["ik_target_position"] = MakeArrayProp("number", "Create a non-rendering endpoint controller at local XYZ under controller_parent_save_id", 3);
			p["ik_pole_position"] = MakeArrayProp("number", "Create a non-rendering pole controller at local XYZ under controller_parent_save_id", 3);
			p["controller_parent_save_id"] = MakeProp("string", "Optional independent folder to contain new controls; default root");
			p["ik_target_name"] = MakeProp("string", "Optional new endpoint controller name");
			p["ik_pole_name"] = MakeProp("string", "Optional new pole controller name");
			p["ik_angle_offset"] = MakeProp("number", "IK angle offset in degrees");
			p["bend_ik_target_save_id"] = MakeProp("string", "Optional Bend-IK target timeline save_id (or 'none')");
			p["bend_ik_influence"] = MakeProp("number", "Bend-IK influence (0..1)");
			p["frame"] = MakeProp("number", "Optional frame to keyframe IK settings");
			tools.append(MakeToolDef("configure_ik", "Inspect native IK/Bend-IK support, targets and solved joints; edit existing modifiers or create endpoint and pole controllers. Controller creation and editing use separate native undo actions.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline to orient toward a live target");
			p["target_save_id"] = MakeProp("string", "Existing transform target save_id, or 'none' to clear");
			p["target_position"] = MakeArrayProp("number", "Create a non-rendering root target at this world position [x,y,z]", 3);
			p["target_name"] = MakeProp("string", "Name for a newly created target controller");
			p["angular_offset"] = MakeArrayProp("number", "Optional XYZ angular offsets in degrees", 3);
			p["blend"] = MakeProp("number", "Native Look-at influence (0..1)");
			p["frame"] = MakeProp("integer", "Frame to edit the Look-at modifier (default current frame)");
			tools.append(MakeToolDef("configure_look_at", "Create or edit a live native Look-at constraint; optionally create a non-rendering target controller. Reuses existing modifiers. Creation and keyframe edits use separate native undo actions.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Model root timeline save_id");
			tools.append(MakeToolDef("capture_pose", "Capture the current local model-part rotations as a reusable pose. Root placement and IK targets are not included.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Compatible model root timeline save_id");
			p["pose"] = MakeProp("object", "Pose object returned by capture_pose");
			p["frame"] = MakeProp("number", "Destination frame (default current frame)");
			p["grouped"] = MakeProp("boolean", "Apply as one undo on aligned existing animated part keys; reject missing keys (default false)");
			tools.append(MakeToolDef("apply_pose", "Keyframe a captured pose on a compatible model. Model part names and parent topology must match. Grouped mode edits aligned existing keys without changing selection; default creates keys with separate undo actions.", p, {"save_id", "pose"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Compatible native human model root");
			p["pose"] = MakeProp("object", "Optional captured pose; omit to mirror current authored rotations");
			p["apply"] = MakeProp("boolean", "Apply the mirrored rotation recipe to the model (default false)");
			p["frame"] = MakeProp("number", "Destination frame when applying (default current frame)");
			p["grouped"] = MakeProp("boolean", "When applying, use one undo on aligned existing animated part keys (default false)");
			tools.append(MakeToolDef("mirror_pose", "Mirror authored local rotations of a native human character with verified symmetric rest transforms and parent topology. Does not mirror placement, bend, IK or scale. Grouped apply edits aligned existing keys; default uses separate native keyframe undo actions.", p, {"save_id"}));
		}
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "list, capture, get, clone, mirror_clone, rename, delete, apply, export_file or import_file");
			p["pose_id"] = MakeProp("string", "Saved pose identifier");
			p["name"] = MakeProp("string", "Unique pose name for capture, clone, mirror_clone or rename; optional new name for imported file");
			p["path"] = MakeProp("string", "Absolute .mipose path for export_file (new) or import_file (existing, up to 1 MiB)");
			p["save_id"] = MakeProp("string", "Model root for capture, mirror_clone or apply");
			p["frame"] = MakeProp("number", "Destination frame for apply (default current frame)");
			p["grouped"] = MakeProp("boolean", "For apply, one native undo on aligned existing animated part keys (default false)");
			tools.append(MakeToolDef("pose_library", "Manage reusable project poses. Capture, clone, mirror clone, rename, delete and import_file use native undoable catalog changes; apply uses native pose keyframes. export_file writes a reusable version 1 pose without changing scene or history. import_file adds a fresh catalog ID but does not apply rotations.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Particle spawner timeline save_id");
			p["spawn_constant"] = MakeProp("boolean", "Continuously spawn particles");
			p["spawn_amount"] = MakeProp("number", "Particles per minute when continuous, or per burst");
			p["spawn_region_use"] = MakeProp("boolean", "Use spawn region");
			p["spawn_region_type"] = MakeProp("string", "Region type: sphere, cube, box, or path");
			p["spawn_region_sphere_radius"] = MakeProp("number", "Sphere spawn radius");
			p["spawn_region_cube_size"] = MakeProp("number", "Cube spawn size");
			p["spawn_region_box_size"] = MakeArrayProp("number", "Box dimensions [x, y, z]", 3);
			QJsonObject path = MakeProp("string", "Path timeline save_id (null clears the path)");
			path["type"] = QJsonArray{"string", "null"};
			p["spawn_region_path_save_id"] = path;
			p["spawn_region_path_radius"] = MakeProp("number", "Path spawn radius");
			p["destroy_at_time"] = MakeProp("boolean", "Destroy particles after time");
			p["destroy_at_time_seconds"] = MakeProp("number", "Particle lifetime in seconds");
			p["destroy_at_amount"] = MakeProp("boolean", "Limit max active particle count");
			p["destroy_at_amount_val"] = MakeProp("number", "Max active particle count");
			tools.append(MakeToolDef("configure_particles", "Configure spawn rate, region, and lifetime settings on a particle_spawner timeline.", p, {"save_id"}));
		}
		tools.append(MakeToolDef("list_resources", "List all imported resources (skins, textures, schematics, models, sounds, packs) in the project.", QJsonObject()));
		{
			QJsonObject p;
			p["offset"] = QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", std::numeric_limits<int>::max()}, {"description", "Start at this index in the native saved-resource list"}};
			p["limit"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 256}, {"description", "Scan at most this many assets per page (default 128)"}};
			p["issues_only"] = MakeProp("boolean", "Return only missing primary files or native resources that are not ready within the scanned page; follow next_offset even when count is zero");
			tools.append(MakeToolDef("get_asset_diagnostics", "Read project resource readiness and ordinary primary-file presence without loading assets. Cached worlds, packs, unsupported paths and built-in resources are not diagnosed as missing. Native ready is not a guarantee of valid decoded content. Counts are for the scanned page.", p));
		}
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "History action: undo or redo");
			tools.append(MakeToolDef("history_action", "Undo or redo the last scene action in Mine-imator.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["output_path"] = MakeProp("string", "Destination video file path (MP4/MOV/WMV)");
			p["width"] = MakeProp("integer", "Video pixel width; defaults to project width, rounds up to an even value");
			p["height"] = MakeProp("integer", "Video pixel height; defaults to project height, rounds up to an even value");
			p["fps"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", std::numeric_limits<int>::max()}, {"default", 30}};
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"quick","standard","realistic"}}, {"default", "realistic"}};
			p["samples"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxSamples}, {"description", "Optional override for Realistic only; does not change project preset"}};
			p["bitrate"] = QJsonObject{{"type", "integer"}, {"default", 4000000}, {"description", "Video bitrate in bps"}};
			p["start_frame"] = QJsonObject{{"type", "number"}, {"default", 0}, {"description", "Optional start frame"}};
			p["end_frame"] = MakeProp("number", "Optional exclusive end frame (default timeline_length)");
			AddNativeCueProps(p);
			p["watermark"] = QJsonObject{{"type", "boolean"}, {"default", false}};
			p["include_audio"] = QJsonObject{{"type", "boolean"}, {"default", false}};
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id to keep active for the entire export");
			tools.append(MakeToolDef("export_video", "Render and export the animation to an MP4/MOV/WMV video file asynchronously. Poll get_export_status with the returned job_id.", p, {"output_path"}));
			QJsonObject queueJob = p;
			queueJob["width"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxWidth}, {"description", "Defaults to project width; rounds up even"}};
			queueJob["height"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxHeight}, {"description", "Defaults to project height; rounds up even"}};
			queueJob["fps"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxFps}, {"default", 30}};
			queueJob["bitrate"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxBitrate}, {"default", 4000000}};
			queueJob["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"default", 0}};
			queueJob["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "Exclusive end greater than start; default timeline length"}};
			queueJob["project_path"] = MakeProp("string", "Optional saved .miproject path; must identify the active project");
			QJsonObject jobSchema{{"type", "object"}, {"properties", queueJob},
				{"required", QJsonArray{"output_path", "camera_save_id"}}, {"additionalProperties", false}};
			QJsonObject jobs = MakeArrayProp("object", "Ordered video jobs for the current saved project; open another saved project while paused to append its jobs");
			jobs["items"] = jobSchema;
			jobs["minItems"] = 1;
			jobs["maxItems"] = RenderQueueMaxJobs;
			tools.append(MakeToolDef("render_queue_add", "Add jobs atomically for the active saved, unchanged project. The queue can retain jobs from multiple projects; open each project explicitly before adding its jobs.",
				QJsonObject{{"jobs", jobs}}, {"jobs"}));
		}
		{
			QJsonObject p;
			p["output_directory"] = MakeProp("string", "New absolute directory in an existing parent; existing directories are never used");
			p["camera_save_id"] = MakeProp("string", "Camera save_id for the entire image sequence");
			p["start_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "First included project frame"}};
			p["end_frame"] = QJsonObject{{"type", "number"}, {"minimum", 0}, {"description", "Exclusive end greater than start"}};
			AddNativeCueProps(p);
			p["width"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxWidth}, {"description", "Default project width"}};
			p["height"] = QJsonObject{{"type", "integer"}, {"minimum", RenderMinSide}, {"maximum", RenderMaxHeight}, {"description", "Default project height"}};
			p["fps"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxFps}, {"default", 30}};
			p["renderer"] = QJsonObject{{"type", "string"}, {"enum", QJsonArray{"quick","standard","realistic"}}, {"default", "realistic"}};
			p["samples"] = QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", RenderMaxSamples}, {"description", "Optional override for Realistic only; does not change project preset"}};
			p["remove_background"] = QJsonObject{{"type", "boolean"}, {"default", false}};
			p["png_compression"] = QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", RenderMaxPngCompression}, {"description", "Optional lossless PNG compression: 0 none, 9 highest; omitted uses encoder default"}};
			p["watermark"] = QJsonObject{{"type", "boolean"}, {"default", false}};
			tools.append(MakeToolDef("export_image_sequence", "Render a bounded frame interval to numbered PNGs asynchronously. Poll get_export_status; cancel retains completed images. Restart in a new directory.", p,
				{"output_directory", "camera_save_id"}));
		}
		{
			QJsonObject p;
			p["job_id"] = MakeProp("string", "Optional job_id returned by export_video or export_image_sequence; only the latest export is retained");
			tools.append(MakeToolDef("get_export_status", "Get the latest asynchronous export state, retained MCP export plan, completed output frames, and native render iteration counts (decimal strings; not quality samples or an ETA). Frame fraction measures completed output frames, not finalization success.", p));
		}
		{
			QJsonObject p;
			p["job_id"] = MakeProp("string", "Current job_id returned by export_video or export_image_sequence");
			tools.append(MakeToolDef("cancel_export", "Request cancellation of the current MCP video or PNG sequence export. Poll get_export_status until cancelled; partial output is retained.", p, {"job_id"}));
		}
		tools.append(MakeToolDef("render_queue_status", "Get saved render queue, progress, terminal status and the next project's path. Project switching is manual.", QJsonObject()));
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "start, pause, resume, cancel, retry, clear, move, remove, reorder or open_next_project");
			p["job_ids"] = MakeArrayProp("string", "For remove: selected records. For reorder: complete pending job order. Queue must be stopped.");
			p["job_id"] = MakeProp("string", "Queue job ID for cancel, retry or move");
			p["direction"] = MakeProp("string", "Required for move: up or down among pending jobs");
			p["project_path"] = MakeProp("string", "Required for open_next_project: exact next_project_path from queue status. Opening a different project resets editor undo history and selection.");
			tools.append(MakeToolDef("render_queue_control", "Control the saved render queue. Remove and clear affect records, never output files.", p, {"action"}));
		}
		tools.append(MakeToolDef("list_enums", "List all valid e_value, e_tl_type, e_cam_fx, e_modifier, and transition names.", QJsonObject()));

		QJsonObject res;
		res["tools"] = tools;
		return res;
	}

	QJsonObject McpServer::HandleToolsCall(const QJsonObject& params)
	{
		if (!params["name"].isString() || params["name"].toString().isEmpty() ||
			(params.contains("arguments") && !params["arguments"].isObject()))
			throw RpcError{-32602, "Tool name and arguments must be a string and an object"};
		QString name = params["name"].toString();
		QJsonObject args = params["arguments"].toObject();

		if (name == "render_queue_status") return MakeJsonResult(RenderQueueStatus());
		if (name == "render_queue_add") return ToolRenderQueueAdd(args);
		if (name == "render_queue_control") return ToolRenderQueueControl(args);
		if (name == "get_export_status")
		{
			if (args.contains("job_id") && (!args["job_id"].isString() || !lastExport.id ||
				args["job_id"].toString() != QString::number(qulonglong(lastExport.id))))
				return MakeTextResult("Export job not found. Only the latest job is retained.", true);
			return MakeJsonResult(SerializeExportStatus());
		}
		if (name == "cancel_export")
		{
			if (!args["job_id"].isString() || !lastExport.id || !lastExport.mcpStarted ||
				args["job_id"].toString() != QString::number(qulonglong(lastExport.id)))
				return MakeTextResult("MCP export job not found. Only the latest job is retained.", true);
			if (lastExport.phase == ExportPhase::Cancelled)
				return MakeJsonResult(SerializeExportStatus());
			if (!global::_app || global::_app->window_state.QStr() != "export_movie" || !lastExport.RequestCancel())
				return MakeTextResult("Export job is not running.", true);
			return MakeJsonResult(SerializeExportStatus());
		}
		if (!global::_app || (!IsAssetsReady() && name != "get_app_state" && name != "list_enums"))
		{
			const QJsonArray tools = HandleToolsList()["tools"].toArray();
			for (const QJsonValue& tool : tools)
				if (tool.toObject()["name"].toString() == name)
					return MakeTextResult(!global::_app ? "Mine-imator app is still starting up." :
						"Mine-imator is still loading Minecraft assets. Wait until get_app_state or /health reports assets_ready=true.", true);
			throw RpcError{-32602, "Unknown tool: " + name};
		}
		if (name == "get_app_state") return ToolGetAppState();
		if (name == "get_shot_context") return ToolGetShotContext(args);
		if (name == "get_render_capabilities") return ToolGetRenderCapabilities(args);
		if (name == "list_enums") return ToolListEnums();
		if (renderQueueRunning || global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image")
		{
			if (name != "get_shader_graph" && name != "get_environment" && name != "get_color_grading" && name != "list_timelines" && name != "get_timeline" && name != "get_timelines" &&
				name != "list_camera_effects" && name != "list_modifiers" && name != "list_resources" && name != "get_asset_diagnostics" && name != "get_audio_waveform" &&
				name != "list_material_presets" && name != "list_grade_presets" && name != "get_lens_presets" && name != "render_preflight" &&
				name != "introspect_capabilities" && name != "get_scene_snapshot" && name != "sample_timeline_motion" &&
				name != "list_motion_presets" && name != "check_camera_visibility" && name != "check_shot_continuity" && name != "compile_shader_graph_ir" &&
				name != "validate_rig_dag" && name != "analyze_motion_clearance" &&
				name != "evaluate_physical_lighting" && name != "plan_world_streaming" &&
				name != "capture_viewport" &&
				!(name == "project_action" && args["action"].toString().toLower() == "list_presets"))
			{
				const QJsonArray tools = HandleToolsList()["tools"].toArray();
				for (const QJsonValue& tool : tools)
					if (tool.toObject()["name"].toString() == name)
						return MakeTextResult("Cannot modify the scene or start another render while an export is in progress.", true);
			}
		}

		if (name == "get_composition_guide") return ToolCompositionGuide(args, false);
		if (name == "set_composition_guide") return ToolCompositionGuide(args, true);
		if (name == "get_environment") return ToolGetEnvironment();
		if (name == "set_environment") return ToolSetEnvironment(args);
		if (name == "list_timelines") return ToolListTimelines(args);
		if (name == "get_timeline") return ToolGetTimeline(args);
		if (name == "get_timelines") return ToolGetTimelines(args);
		if (name == "create_object") return ToolCreateObject(args);
		if (name == "delete_timeline") return ToolDeleteTimeline(args);
		if (name == "duplicate_timeline") return ToolDuplicateTimeline(args);
		if (name == "select_timelines") return ToolSelectTimelines(args);
		if (name == "rename_timeline") return ToolRenameTimeline(args);
		if (name == "rename_timelines") return ToolRenameTimelines(args);
		if (name == "set_timeline_parent") return ToolSetTimelineParent(args);
		if (name == "set_timeline_flags") return ToolSetTimelineFlags(args);
		if (name == "set_renderer_visibility") return ToolSetRendererVisibility(args);
		if (name == "set_light_shadows") return ToolSetLightShadows(args);
		if (name == "set_light_falloff") return ToolSetLightFalloff(args);
		if (name == "set_area_light_shape") return ToolSetAreaLightShape(args);
		if (name == "configure_light_beam") return ToolConfigureLightBeam(args);
		if (name == "configure_light_gobo") return ToolConfigureLightGobo(args);
		if (name == "set_rotation_pivot") return ToolSetRotationPivot(args);
		if (name == "set_timeline_values") return ToolSetTimelineValues(args);
		if (name == "set_light_temperature") return ToolSetLightTemperature(args);
		if (name == "set_light_output_keys") return ToolSetLightOutputKeys(args);
		if (name == "camera_look_at") return ToolCameraLookAt(args);
		if (name == "get_camera_framing") return ToolGetCameraFraming(args);
		if (name == "get_video_templates") return ToolGetVideoTemplates(args);
		if (name == "set_video_template") return ToolSetVideoTemplate(args);
		if (name == "get_camera_exposure") return ToolCameraExposure(args, false);
		if (name == "configure_camera_dof") return ToolConfigureCameraDof(args);
		if (name == "configure_camera_bloom") return ToolConfigureCameraBloom(args);
		if (name == "configure_camera_grade") return ToolConfigureCameraGrade(args);
		if (name == "set_camera_exposure_keys") return ToolCameraExposure(args, true);
		if (name == "get_camera_lens") return ToolGetCameraLens(args);
		if (name == "set_camera_lens") return ToolSetCameraLens(args);
		if (name == "set_camera_lens_keys") return ToolSetCameraLensKeys(args);
		if (name == "get_camera_cut_sheet") return ToolCameraCutSheet(args);
		if (name == "get_camera_cut") return ToolCameraCut(args, false);
		if (name == "set_camera_cut") return ToolCameraCut(args, true);
		if (name == "get_camera_focus_target") return ToolCameraFocusTarget(args, false);
		if (name == "set_camera_focus_target") return ToolCameraFocusTarget(args, true);
		if (name == "add_keyframe") return ToolAddKeyframe(args);
		if (name == "set_keyframes") return ToolSetKeyframes(args);
		if (name == "save_animation_clip") return ToolSaveAnimationClip(args);
		if (name == "apply_animation_clip") return ToolApplyAnimationClip(args);
		if (name == "set_keyframe_positions") return ToolSetKeyframePositions(args);
		if (name == "set_keyframe_transforms") return ToolSetKeyframeTransforms(args);
		if (name == "set_keyframe_curve") return ToolSetKeyframeCurve(args);
		if (name == "set_keyframe_channel_curve") return ToolSetKeyframeChannelCurve(args);
		if (name == "delete_keyframe") return ToolDeleteKeyframe(args);
		if (name == "delete_keyframes") return ToolDeleteKeyframes(args);
		if (name == "list_animation_layers" || name == "create_animation_layer_clip" || name == "set_animation_layer" ||
			name == "remove_animation_layer" || name == "set_animation_layer_active_set" || name == "delete_animation_layer_clip" ||
			name == "rename_animation_layer_clip" || name == "export_animation_layer_clip" ||
			name == "import_animation_layer_clip") return ToolAnimationLayers(name, args);
		if (name == "set_playback") return ToolSetPlayback(args);
		if (name == "add_camera_effect") return ToolAddCameraEffect(args);
		if (name == "list_camera_effects") return ToolListCameraEffects(args);
		if (name == "add_modifier") return ToolAddModifier(args);
		if (name == "list_modifiers") return ToolListModifiers(args);
		if (name == "configure_ik") return ToolConfigureIK(args);
		if (name == "configure_look_at") return ToolConfigureLookAt(args);
		if (name == "capture_pose") return ToolCapturePose(args);
		if (name == "apply_pose") return ToolApplyPose(args);
		if (name == "mirror_pose") return ToolMirrorPose(args);
		if (name == "pose_library") return ToolPoseLibrary(args);
		if (name == "configure_particles") return ToolConfigureParticles(args);
		if (name == "set_planar_mirror") return ToolSetPlanarMirror(args);
		if (name == "configure_smoke_simulation") return ToolConfigureSmokeSimulation(args);
		if (name == "set_render_settings") return ToolSetRenderSettings(args);
		if (name == "get_shader_graph") return ToolGetShaderGraph(args);
		if (name == "set_shader_graph") return ToolSetShaderGraph(args);
		if (name == "duplicate_shader_graph_nodes") return ToolDuplicateShaderGraphNodes(args);
		if (name == "export_shader_graph") return ToolExportShaderGraph(args);
		if (name == "import_shader_graph") return ToolImportShaderGraph(args);
		if (name == "list_material_presets") return ToolListMaterialPresets();
		if (name == "apply_material_preset") return ToolApplyMaterialPreset(args);
		if (name == "get_color_grading") return ToolGetColorGrading();
		if (name == "set_color_grading") return ToolSetColorGrading(args);
		if (name == "get_grade_preset") return ToolGetGradePreset(args);
		if (name == "apply_grade_preset") return ToolApplyGradePreset(args);
		if (name == "export_grade_preset") return ToolExportGradePreset(args);
		if (name == "import_grade_preset") return ToolImportGradePreset(args);
		if (name == "list_grade_presets") return ToolListGradePresets();
		if (name == "apply_named_grade_preset") return ToolApplyNamedGradePreset(args);
		if (name == "create_lighting_rig") return ToolCreateLightingRig(args);
		if (name == "create_camera_rig") return ToolCreateCameraRig(args);
		if (name == "get_lens_presets") return ToolGetLensPresets();
		if (name == "apply_lens_preset") return ToolApplyLensPreset(args);
		if (name == "shift_keyframes") return ToolShiftKeyframes(args);
		if (name == "align_timelines") return ToolAlignTimelines(args);
		if (name == "sync_markers_to_audio_peaks") return ToolSyncMarkersToAudioPeaks(args);
		if (name == "render_preflight") return ToolRenderPreflight(args);
		if (name == "introspect_capabilities") return ToolIntrospectCapabilities();
		if (name == "get_scene_snapshot") return ToolGetSceneSnapshot(args);
		if (name == "batch_execute") return ToolBatchExecute(args);
		if (name == "configure_hdri_environment") return ToolConfigureHdriEnvironment(args);
		if (name == "retarget_pose") return ToolRetargetPose(args);
		if (name == "smooth_keyframes") return ToolSmoothKeyframes(args);
		if (name == "sample_timeline_motion") return ToolSampleTimelineMotion(args);
		if (name == "render_contact_sheet") return ToolRenderContactSheet(args);
		if (name == "project_checkpoint") return ToolProjectCheckpoint(args);
		if (name == "list_motion_presets") return ToolListMotionPresets();
		if (name == "apply_motion_preset") return ToolApplyMotionPreset(args);
		if (name == "check_camera_visibility") return ToolCheckCameraVisibility(args);
		if (name == "check_shot_continuity") return ToolCheckShotContinuity(args);
		if (name == "production_manifest") return ToolProductionManifest(args);
		if (name == "compile_shader_graph_ir") return ToolCompileShaderGraphIr(args);
		if (name == "validate_rig_dag") return ToolValidateRigDag(args);
		if (name == "apply_spring_dynamics") return ToolApplySpringDynamics(args);
		if (name == "lock_foot_contact") return ToolLockFootContact(args);
		if (name == "analyze_motion_clearance") return ToolAnalyzeMotionClearance(args);
		if (name == "configure_audio_envelope") return ToolConfigureAudioEnvelope(args);
		if (name == "evaluate_physical_lighting") return ToolEvaluatePhysicalLighting(args);
		if (name == "plan_world_streaming") return ToolPlanWorldStreaming(args);
		if (name == "project_action") return ToolProjectAction(args);
		if (name == "import_asset") return ToolImportAsset(args);
		if (name == "export_world_schematic") return ToolExportWorldSchematic(args);
		if (name == "import_asset_to_scene") return ToolImportAssetToScene(args);
		if (name == "export_rig") return ToolExportRig(args);
		if (name == "bind_resource") return ToolBindResource(args);
		if (name == "get_audio_waveform") return ToolGetAudioWaveform(args);
		if (name == "configure_audio_clip") return ToolConfigureAudioClip(args);
		if (name == "set_audio_clip_gains") return ToolSetAudioClipGains(args);
		if (name == "set_audio_clip_ranges") return ToolSetAudioClipRanges(args);
		if (name == "move_audio_clips") return ToolMoveAudioClips(args);
		if (name == "move_keyframes") return ToolMoveExistingKeys(args, false);
		if (name == "retime_keyframes") return ToolRetimeKeyframes(args);
		if (name == "list_audio_clips") return ToolListAudioClips(args);
		if (name == "timeline_markers") return ToolTimelineMarkers(args);
		if (name == "get_audio_track_meter") return ToolGetAudioTrackMeter(args);
		if (name == "get_audio_spatial") return ToolAudioSpatial(args, false);
		if (name == "set_audio_spatial") return ToolAudioSpatial(args, true);
		if (name == "list_resources") return ToolListResources();
		if (name == "get_asset_diagnostics") return ToolGetAssetDiagnostics(args);
		if (name == "history_action") return ToolHistoryAction(args);
		if (name == "capture_viewport") return ToolCaptureViewport(args);
		if (name == "render_camera_frame") return ToolRenderCameraFrame(args);
		if (name == "export_render_passes") return ToolExportRenderPasses(args);
		if (name == "export_video") return ToolExportVideo(args);
		if (name == "export_image_sequence") return ToolExportImageSequence(args);
		throw RpcError{-32602, "Unknown tool: " + name};
	}

	QJsonObject McpServer::HandleResourcesList()
	{
		QJsonArray resources;
		auto addRes = [&](const QString& uri, const QString& name, const QString& desc) {
			QJsonObject r;
			r["uri"] = uri;
			r["name"] = name;
			r["description"] = desc;
			r["mimeType"] = "application/json";
			resources.append(r);
		};
		addRes("mineimator://state", "App State", "Live Mine-imator project, playback, and render state");
		addRes("mineimator://environment", "Environment & Sky", "Live sky time, lighting, fog, clouds, ground, and godray settings");
		addRes("mineimator://scene", "Scene Graph", "Live hierarchy of all timelines in the current project");
		addRes("mineimator://enums", "Valid Enums", "All valid e_value, e_tl_type, e_cam_fx, and e_modifier names");
		QJsonObject res;
		res["resources"] = resources;
		return res;
	}

	QJsonObject McpServer::HandleResourcesRead(const QJsonObject& params)
	{
		if (!params["uri"].isString() || params["uri"].toString().isEmpty())
			throw RpcError{-32602, "Resource uri must be a string"};
		QString uri = params["uri"].toString();
		if (uri != "mineimator://state" && uri != "mineimator://enums" &&
			uri != "mineimator://environment" && uri != "mineimator://scene")
			throw RpcError{-32002, "Unknown resource URI: " + uri};
		if (!global::_app)
			throw RpcError{-32000, "Mine-imator app is still starting up"};
		if (uri != "mineimator://state" && uri != "mineimator://enums" && !IsAssetsReady())
			throw RpcError{-32000, "Mine-imator is still loading Minecraft assets"};
		QJsonObject toolRes;
		if (uri == "mineimator://state")
			toolRes = ToolGetAppState();
		else if (uri == "mineimator://environment")
			toolRes = ToolGetEnvironment();
		else if (uri == "mineimator://scene")
			toolRes = ToolListTimelines();
		else
			toolRes = ToolListEnums();

		QJsonArray content = toolRes["content"].toArray();
		if (content.isEmpty() || !content[0].toObject()["text"].isString())
			throw RpcError{-32603, "Invalid resource result"};
		QString text = content[0].toObject()["text"].toString();
		if (toolRes["isError"].toBool())
			throw RpcError{-32000, text};
		QJsonObject item;
		item["uri"] = uri;
		item["mimeType"] = "application/json";
		item["text"] = text;
		QJsonArray contents;
		contents.append(item);
		QJsonObject res;
		res["contents"] = contents;
		return res;
	}

	// ---- Tool Implementations ----

	QJsonObject McpServer::ToolGetAppState()
	{
		QJsonObject o;
		o["assets_ready"] = IsAssetsReady();
		o["world_axes"] = "+X right, +Y forward, +Z up";
		o["project_name"] = global::_app->project_name.ToStr().QStr();
		o["project_folder"] = global::_app->project_folder.QStr();
		o["project_file"] = global::_app->project_file.ToStr().QStr();
		o["project_changed"] = global::_app->project_changed != 0;
		o["project_video_width"] = qint64(global::_app->project_video_width.ToInt());
		o["project_video_height"] = qint64(global::_app->project_video_height.ToInt());
		o["timeline_marker"] = global::_app->timeline_marker.ToReal();
		o["timeline_length"] = global::_app->timeline_length.ToReal();
		o["project_tempo"] = global::_app->project_tempo.ToReal();
		o["timeline_playing"] = bool(global::_app->timeline_playing);
		o["timeline_repeat_mode"] = bool(global::_app->timeline_seamless_repeat) ? "seamless" :
			(bool(global::_app->timeline_repeat) ? "repeat" : "off");
		o["project_render_samples"] = global::_app->project_render_samples.ToReal();
		o["project_render_shadows"] = bool(global::_app->project_render_shadows);
		o["project_render_planar_mirrors"] = bool(global::_app->project_render_planar_mirrors);
		o["project_render_smoke_simulation"] = bool(global::_app->project_render_smoke_simulation);
		o["window_state"] = global::_app->window_state.QStr();
		o["placing"] = bool(global::_app->window_place);
		o["export"] = SerializeExportStatus();
		o["render_queue"] = RenderQueueStatus();
		if (global::_app->timeline_camera != null_)
		{
			if (obj_timeline* cam = ObjTypeOpt(obj_timeline, global::_app->timeline_camera.ToInt()))
				o["active_camera_save_id"] = cam->save_id.ToStr().QStr();
		}
		if (global::_app->window_state.QStr() == "export_movie")
		{
			o["export_filename"] = global::_app->export_filename.QStr();
			o["export_frame"] = global::_app->exportmovie_frame;
			o["export_total_frames"] = qint64(lastExport.total);
		}
		QJsonArray selIds;
		if (List* tls = FindList(global::_app->project_timeline_list))
		{
			o["timeline_count"] = qint64(tls->vec.size());
			for (IntType i = 0; i < tls->vec.size(); i++)
			{
				if (obj_timeline* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt()))
					if (bool(tl->selected))
						selIds.append(tl->save_id.ToStr().QStr());
			}
		}
		o["selected_save_ids"] = selIds;
		return MakeJsonResult(o);
	}

	QJsonObject McpServer::ToolCompositionGuide(const QJsonObject& args, bool apply)
	{
		auto* a = global::_app;
		auto* mainView = ObjTypeOpt(obj_view, a->view_main);
		auto* secondView = ObjTypeOpt(obj_view, a->view_second);
		const List* modes = FindList(global::composition_guide_list);
		if (!mainView || !secondView || !modes)
			return MakeTextResult("Editor views are not initialized.", true);
		const IntType previous = a->project_composition_guide;
		bool changed = false;
		if (apply)
		{
			IntType mode = previous;
			if (args.contains("mode"))
			{
				if (!args["mode"].isString())
					return MakeTextResult("mode must be a composition guide name.", true);
				mode = -IntType(1);
				for (IntType i = 0; i < modes->vec.size(); ++i)
					if (modes->vec[i].value.ToStr().QStr() == args["mode"].toString())
					{
						mode = i;
						break;
					}
				if (mode < 0)
					return MakeTextResult("Unknown composition guide mode.", true);
			}
			if ((args.contains("main_enabled") && !args["main_enabled"].isBool()) ||
				(args.contains("second_enabled") && !args["second_enabled"].isBool()))
				return MakeTextResult("View visibility must be boolean.", true);
			if (mode != previous)
			{
				action_project_composition_guide(ScopeAny(a->id), mode);
				changed = true;
			}
			if (args.contains("main_enabled") && bool(mainView->grid) != args["main_enabled"].toBool())
			{
				mainView->grid = args["main_enabled"].toBool();
				changed = true;
			}
			if (args.contains("second_enabled") && bool(secondView->grid) != args["second_enabled"].toBool())
			{
				secondView->grid = args["second_enabled"].toBool();
				changed = true;
			}
		}
		const IntType mode = a->project_composition_guide;
		QJsonObject out{{"mode", mode >= 0 && mode < modes->vec.size() ? modes->vec[mode].value.ToStr().QStr() : QString()},
			{"main_enabled", bool(mainView->grid)}, {"second_enabled", bool(secondView->grid)},
			{"changed", changed}};
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolGetEnvironment()
	{
		QJsonObject o;
		auto* a = global::_app;
		o["sky_time"] = a->env_sky_time.ToReal();
		o["sky_rotation"] = a->env_sky_rotation.ToReal();
		o["sunlight_strength"] = a->env_sunlight_strength.ToReal();
		o["sunlight_volume_strength"] = a->env_sunlight_volume_strength.ToReal();
		o["sunlight_specular_strength"] = a->env_sunlight_specular_strength.ToReal();
		o["sunlight_angle"] = a->env_sunlight_angle.ToReal();
		o["twilight"] = bool(a->env_twilight);
		o["sky_clouds_show"] = bool(a->env_sky_clouds_show);
		o["sky_clouds_speed"] = a->env_sky_clouds_speed.ToReal();
		o["ground_show"] = bool(a->env_ground_show);
		o["ground_name"] = a->env_ground_name.ToStr().QStr();
		o["biome"] = a->env_biome.ToStr().QStr();
		o["sky_color"] = ColorToHex(a->env_sky_color.ToInt());
		o["sky_clouds_color"] = ColorToHex(a->env_sky_clouds_color.ToInt());
		o["sunlight_color"] = ColorToHex(a->env_sunlight_color.ToInt());
		o["ambient_color"] = ColorToHex(a->env_ambient_color.ToInt());
		o["night_sky_color"] = ColorToHex(a->env_night_sky_color.ToInt());
		o["night_sky_clouds_color"] = ColorToHex(a->env_night_sky_clouds_color.ToInt());
		o["night_sky_stars_color"] = ColorToHex(a->env_night_sky_stars_color.ToInt());
		o["night_color"] = ColorToHex(a->env_night_color.ToInt());
		o["fog_show"] = bool(a->env_fog_show);
		o["fog_sky"] = bool(a->env_fog_sky);
		o["fog_color_custom"] = bool(a->env_fog_color_custom);
		o["fog_color"] = ColorToHex(a->env_fog_color.ToInt());
		o["fog_custom_object_color"] = bool(a->env_fog_custom_object_color);
		o["fog_object_color"] = ColorToHex(a->env_fog_object_color.ToInt());
		o["fog_distance"] = a->env_fog_distance.ToReal();
		o["fog_size"] = a->env_fog_size.ToReal();
		o["fog_height"] = a->env_fog_height.ToReal();
		o["wind"] = bool(a->env_wind);
		o["wind_speed"] = a->env_wind_speed.ToReal();
		o["wind_strength"] = a->env_wind_strength.ToReal();
		o["brightness"] = a->env_brightness.ToReal();
		o["godray_show"] = bool(a->env_godray_show);
		o["godray_strength"] = a->env_godray_strength.ToReal();
		o["godray_density"] = a->env_godray_density.ToReal();
		return MakeJsonResult(o);
	}

	QJsonObject McpServer::ToolSetEnvironment(const QJsonObject& args)
	{
		auto* a = global::_app;
		if (args.contains("sky_time")) a->env_sky_time = args["sky_time"].toDouble();
		if (args.contains("sky_rotation")) a->env_sky_rotation = args["sky_rotation"].toDouble();
		if (args.contains("sunlight_strength")) a->env_sunlight_strength = args["sunlight_strength"].toDouble();
		if (args.contains("sunlight_volume_strength")) a->env_sunlight_volume_strength = args["sunlight_volume_strength"].toDouble();
		if (args.contains("sunlight_specular_strength")) a->env_sunlight_specular_strength = args["sunlight_specular_strength"].toDouble();
		if (args.contains("sunlight_angle")) a->env_sunlight_angle = args["sunlight_angle"].toDouble();
		if (args.contains("twilight")) a->env_twilight = BoolType(args["twilight"].toBool());
		if (args.contains("sky_clouds_show")) a->env_sky_clouds_show = BoolType(args["sky_clouds_show"].toBool());
		if (args.contains("sky_clouds_speed")) a->env_sky_clouds_speed = args["sky_clouds_speed"].toDouble();
		if (args.contains("ground_show")) a->env_ground_show = BoolType(args["ground_show"].toBool());
		if (args.contains("sky_color")) a->env_sky_color = ParseColorValue(args["sky_color"], a->env_sky_color.ToInt());
		if (args.contains("sky_clouds_color")) a->env_sky_clouds_color = ParseColorValue(args["sky_clouds_color"], a->env_sky_clouds_color.ToInt());
		if (args.contains("sunlight_color")) a->env_sunlight_color = ParseColorValue(args["sunlight_color"], a->env_sunlight_color.ToInt());
		if (args.contains("ambient_color")) a->env_ambient_color = ParseColorValue(args["ambient_color"], a->env_ambient_color.ToInt());
		if (args.contains("night_sky_color")) a->env_night_sky_color = ParseColorValue(args["night_sky_color"], a->env_night_sky_color.ToInt());
		if (args.contains("night_sky_clouds_color")) a->env_night_sky_clouds_color = ParseColorValue(args["night_sky_clouds_color"], a->env_night_sky_clouds_color.ToInt());
		if (args.contains("night_sky_stars_color")) a->env_night_sky_stars_color = ParseColorValue(args["night_sky_stars_color"], a->env_night_sky_stars_color.ToInt());
		if (args.contains("night_color")) a->env_night_color = ParseColorValue(args["night_color"], a->env_night_color.ToInt());
		if (args.contains("fog_show")) a->env_fog_show = BoolType(args["fog_show"].toBool());
		if (args.contains("fog_sky")) a->env_fog_sky = BoolType(args["fog_sky"].toBool());
		if (args.contains("fog_color_custom")) a->env_fog_color_custom = BoolType(args["fog_color_custom"].toBool());
		if (args.contains("fog_color")) a->env_fog_color = ParseColorValue(args["fog_color"], a->env_fog_color.ToInt());
		if (args.contains("fog_custom_object_color")) a->env_fog_custom_object_color = BoolType(args["fog_custom_object_color"].toBool());
		if (args.contains("fog_object_color")) a->env_fog_object_color = ParseColorValue(args["fog_object_color"], a->env_fog_object_color.ToInt());
		if (args.contains("fog_distance")) a->env_fog_distance = args["fog_distance"].toDouble();
		if (args.contains("fog_size")) a->env_fog_size = args["fog_size"].toDouble();
		if (args.contains("fog_height")) a->env_fog_height = args["fog_height"].toDouble();
		if (args.contains("wind")) a->env_wind = BoolType(args["wind"].toBool());
		if (args.contains("wind_speed")) a->env_wind_speed = args["wind_speed"].toDouble();
		if (args.contains("wind_strength")) a->env_wind_strength = args["wind_strength"].toDouble();
		if (args.contains("brightness")) a->env_brightness = args["brightness"].toDouble();
		if (args.contains("godray_show")) a->env_godray_show = BoolType(args["godray_show"].toBool());
		if (args.contains("godray_strength")) a->env_godray_strength = args["godray_strength"].toDouble();
		if (args.contains("godray_density")) a->env_godray_density = args["godray_density"].toDouble();

		if (!args.isEmpty())
			a->project_changed = true;
		env_sky_update();
		env_sky_update_sun(ScopeAny(global::_app->id));
		return ToolGetEnvironment();
	}

	QJsonObject McpServer::ToolListTimelines(const QJsonObject& args)
	{
		const bool query = args.contains("offset") || args.contains("limit") || args.contains("type_ids") ||
			args.contains("parent_save_id") || args.contains("name_contains") || args.contains("selected") || args.contains("compact");
		int offset = 0, limit = 128;
		auto readInt = [](const QJsonValue& v, int minimum, int maximum, int& target) {
			const double value = v.toDouble(-1);
			if (!v.isDouble() || !std::isfinite(value) || value != std::floor(value) || value < minimum || value > maximum)
				return false;
			target = int(value);
			return true;
		};
		if ((args.contains("offset") && !readInt(args["offset"], 0, std::numeric_limits<int>::max(), offset)) ||
			(args.contains("limit") && !readInt(args["limit"], 1, 256, limit)))
			return MakeTextResult("offset must be a nonnegative integer and limit must be 1 to 256.", true);

		QSet<IntType> types;
		if (args.contains("type_ids"))
		{
			const QJsonArray ids = args["type_ids"].toArray();
			if (!args["type_ids"].isArray() || ids.isEmpty() || ids.size() > 32)
				return MakeTextResult("type_ids must contain 1 to 32 distinct nonnegative integers.", true);
			for (const QJsonValue& v : ids)
			{
				int id;
				if (!readInt(v, 0, std::numeric_limits<int>::max(), id) || types.contains(IntType(id)))
					return MakeTextResult("type_ids must contain 1 to 32 distinct nonnegative integers.", true);
				types.insert(IntType(id));
			}
		}
		const bool hasParent = args.contains("parent_save_id");
		const QJsonValue parent = args["parent_save_id"];
		if (hasParent && !parent.isNull() && (!parent.isString() || parent.toString().isEmpty() || parent.toString().size() > 256))
			return MakeTextResult("parent_save_id must be a nonempty string of at most 256 characters or null.", true);
		const QString parentId = parent.toString();
		const QString name = args["name_contains"].toString();
		if (args.contains("name_contains") && (!args["name_contains"].isString() || name.isEmpty() || name.size() > 256))
			return MakeTextResult("name_contains must be a nonempty string of at most 256 characters.", true);
		if ((args.contains("selected") && !args["selected"].isBool()) || (args.contains("compact") && !args["compact"].isBool()))
			return MakeTextResult("selected and compact must be booleans.", true);
		const bool hasSelection = args.contains("selected");
		const bool selected = args["selected"].toBool();
		const bool compact = args["compact"].toBool();
		QJsonArray arr;
		qint64 total = 0;
		if (List* tls = FindList(global::_app->project_timeline_list))
		{
			for (IntType i = 0; i < tls->vec.size(); i++)
			{
				auto* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt());
				if (!tl || (!types.isEmpty() && !types.contains(tl->type.ToInt())) ||
					(hasSelection && bool(tl->selected) != selected) ||
					(!name.isEmpty() && !tl->display_name.ToStr().QStr().contains(name, Qt::CaseInsensitive)))
					continue;
				if (hasParent)
				{
					if (parent.isNull())
					{
						if (tl->parent != global::_app->id)
							continue;
					}
					else
					{
						if (tl->parent == global::_app->id)
							continue;
						auto* p = ObjTypeOpt(obj_timeline, tl->parent.ToInt());
						if (!p || p->save_id.ToStr().QStr() != parentId)
							continue;
					}
				}
				if (total++ < offset || (query && arr.size() >= limit))
					continue;
				arr.append(compact ? SerializeTimelineIdentity(tl) : SerializeTimelineSummary(tl));
			}
		}
		QJsonObject out;
		out["count"] = arr.size();
		out["timelines"] = arr;
		if (query)
		{
			const qint64 next = qint64(offset) + arr.size();
			QJsonObject page{{"offset", offset}, {"limit", limit}, {"total", total}};
			page["next_offset"] = next < total ? QJsonValue(next) : QJsonValue(QJsonValue::Null);
			out["page"] = page;
		}
		return MakeJsonResult(out);
	}

	struct KeyframePage
	{
		bool enabled = false;
		int offset = 0;
		int limit = 128;
	};

	static bool ReadKeyframePage(const QJsonObject& args, KeyframePage& page)
	{
		page.enabled = args.contains("keyframe_offset") || args.contains("keyframe_limit");
		auto read = [&](const char* key, int minimum, int maximum, int& target) {
			if (!args.contains(key))
				return true;
			const double value = args[key].toDouble(-1);
			if (!args[key].isDouble() || !std::isfinite(value) || value != std::floor(value) ||
				value < minimum || value > maximum)
				return false;
			target = int(value);
			return true;
		};
		return read("keyframe_offset", 0, std::numeric_limits<int>::max(), page.offset) &&
			read("keyframe_limit", 1, 256, page.limit);
	}

	static QJsonObject SerializeTimelineDetails(obj_timeline* tl, bool includeKeyframes, bool includeChildren, const KeyframePage& page)
	{
		QJsonObject o = SerializeTimelineSummary(tl);
		if (tl->mode_visible.Size() > e_renderer_REALISTIC)
			o["renderer_visibility"] = QJsonObject{{"quick", bool(tl->mode_visible.Value(e_renderer_QUICK))},
				{"standard", bool(tl->mode_visible.Value(e_renderer_STANDARD))}, {"realistic", bool(tl->mode_visible.Value(e_renderer_REALISTIC))}};
		if (type_is_light(tl->type))
		{
			o["casts_shadows"] = bool(tl->shadows > 0);
			o["falloff_mode"] = tl->realistic_falloff > 0 ? "inverse_square" : "legacy";
		}
		if (tl->type == e_tl_type_AREA_LIGHT)
			o["area_light_shape"] = tl->area_disk > 0 ? "disk" : "rectangle";
		o["animated"] = bool(tl->animated);
		o["values"] = SerializeValues(tl->value, tl->value_default);

		if (includeKeyframes)
		{
			QJsonArray kfsArr;
			qint64 count = 0;
			if (List* kfs = FindList(tl->keyframe_list))
			{
				for (IntType i = 0; i < kfs->vec.size(); i++)
				{
					if (obj_keyframe* kf = ObjTypeOpt(obj_keyframe, kfs->vec[i].value.ToInt()))
					{
						if (page.enabled && (count++ < page.offset || kfsArr.size() >= page.limit))
							continue;
						QJsonObject ko;
						ko["id"] = qint64(kf->id);
						ko["frame"] = kf->position.ToReal();
						ko["selected"] = bool(kf->selected);
						ko["values"] = SerializeValues(kf->value, tl->value_default);
						ko["curve"] = SerializeKeyframeCurve(kf);
						if (const auto* independent = CachedChannelCurves(kf->value.Value(e_value_CHANNEL_CURVES)))
							ko["channel_curves"] = ChannelCurves::EncodeObject(*independent);
						kfsArr.append(ko);
					}
				}
			}
			o["keyframes"] = kfsArr;
			if (page.enabled)
			{
				const qint64 next = qint64(page.offset) + kfsArr.size();
				QJsonObject info{{"offset", page.offset}, {"limit", page.limit}, {"total", count}};
				info["next_offset"] = next < count ? QJsonValue(next) : QJsonValue(QJsonValue::Null);
				o["keyframe_page"] = info;
			}
		}

		if (tl->planar_mirror)
		{
			QJsonObject pm;
			pm["mix"] = tl->planar_mirror_mix.ToReal();
			pm["roughness"] = tl->planar_mirror_roughness.ToReal();
			pm["tint"] = ColorToHex(tl->planar_mirror_tint.ToInt());
			o["planar_mirror_settings"] = pm;
		}
		if (tl->smoke_sim_enabled)
		{
			QJsonObject sm;
			sm["emit"] = bool(tl->smoke_sim_emit);
			sm["live_preview"] = bool(tl->smoke_sim_live_preview);
			sm["density"] = tl->smoke_sim_density.ToReal();
			sm["buoyancy"] = tl->smoke_sim_buoyancy.ToReal();
			sm["dissipation"] = tl->smoke_sim_dissipation.ToReal();
			sm["resolution"] = tl->smoke_sim_resolution.ToReal();
			sm["baked"] = bool(tl->smoke_sim_baked);
			o["smoke_simulation_settings"] = sm;
		}
		if (tl->type == e_tl_type_TEXT && e_value_TEXT < tl->value.Arr().Size())
			o["text"] = tl->value.Value(e_value_TEXT).ToStr().QStr();

		if (includeChildren)
		{
			QJsonArray childrenArr;
			CollectChildrenRecursive(tl, childrenArr);
			if (!childrenArr.isEmpty())
				o["children"] = childrenArr;
		}

		return o;
	}

	QJsonObject McpServer::ToolGetTimeline(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		KeyframePage page;
		if (!ReadKeyframePage(args, page))
			return MakeTextResult("Invalid keyframe pagination: offset must be a nonnegative integer, limit must be 1 to 256.", true);
		return MakeJsonResult(SerializeTimelineDetails(tl, true, true, page));
	}

	QJsonObject McpServer::ToolGetTimelines(const QJsonObject& args)
	{
		QJsonArray ids = args["save_ids"].toArray();
		if (ids.isEmpty() || ids.size() > 32)
			return MakeTextResult("Expected 1 to 32 timeline save_ids.", true);
		for (const QString& key : {QString("include_keyframes"), QString("include_children")})
			if (args.contains(key) && !args[key].isBool())
				return MakeTextResult(key + " must be a boolean.", true);

		const bool includeKeyframes = args["include_keyframes"].toBool(true);
		const bool includeChildren = args["include_children"].toBool(false);
		KeyframePage page;
		if (!ReadKeyframePage(args, page))
			return MakeTextResult("Invalid keyframe pagination: offset must be a nonnegative integer, limit must be 1 to 256.", true);
		if (page.enabled && !includeKeyframes)
			return MakeTextResult("Keyframe pagination requires include_keyframes=true.", true);
		QStringList seen;
		QJsonArray timelines;
		for (const QJsonValue& id : ids)
		{
			const QString sid = id.toString();
			if (!id.isString() || sid.isEmpty() || seen.contains(sid))
				return MakeTextResult("Expected unique nonempty timeline save_ids.", true);
			seen.append(sid);
			obj_timeline* tl = FindTimelineByArg(QJsonObject{{"save_id", sid}});
			if (!tl)
				return MakeTextResult("Timeline not found: " + sid, true);
			timelines.append(SerializeTimelineDetails(tl, includeKeyframes, includeChildren, page));
		}
		return MakeJsonResult(QJsonObject{{"count", timelines.size()}, {"timelines", timelines}});
	}

	QJsonObject McpServer::ToolCreateObject(const QJsonObject& args)
	{
		QString typeStr = args["type"].toString().trimmed().toLower();
		obj_bench_settings* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
		if (!bench)
			return MakeTextResult("Bench settings not initialized.", true);

		VarType parent = global::_app->id;
		if (args.contains("parent_save_id") && args["parent_save_id"].toString() != "root")
		{
			parent = save_id_find(StringType(args["parent_save_id"].toString()));
			if (parent == null_ || !ObjTypeOpt(obj_timeline, parent.ToInt()))
				return MakeTextResult("Parent timeline not found.", true);
		}

		const bool controller = typeStr == "controller" || typeStr == "null";
		const bool folder = typeStr == "folder" || controller;
		if (controller)
		{
			if ((args.contains("name") && !args["name"].isString()) ||
				args.contains("skin_path") || args.contains("texture_path") || args.contains("look_at") ||
				args.contains("text") || args.contains("character_model") ||
				(args.contains("values") && !args["values"].isObject()))
				return MakeTextResult("Controllers accept a name, parent and local transform values only.", true);
			if (parent != global::_app->id)
			{
				obj_timeline* owner = ObjTypeOpt(obj_timeline, parent.ToInt());
				if (!owner || owner->type == e_tl_type_MODIFIER || !owner->value_type.IntValue(e_value_type_HIERARCHY))
					return MakeTextResult("Controller parent must support hierarchy.", true);
			}
			const QJsonObject values = args["values"].toObject();
			QSet<IntType> channels;
			for (auto it = values.constBegin(); it != values.constEnd(); ++it)
			{
				const IntType vid = FindListIndexCI(global::value_name_list, it.key());
				if (vid < e_value_POS_X || vid > e_value_SCA_Z || channels.contains(vid) ||
					!it.value().isDouble() || !std::isfinite(it.value().toDouble()))
					return MakeTextResult("Invalid controller transform: " + it.key(), true);
				channels.insert(vid);
			}
		}

		obj_timeline* created = nullptr;
		if (folder)
		{
			const QSet<IntType> previous = TimelineIds();
			const VarType name = args["name"].isString() ? VarType(StringType(args["name"].toString())) :
				(controller ? VarType(StringType("Controller")) : VarType(null_));
			action_tl_folder(ScopeAny(global::_app->id), parent, name);
			if (global::tl_edit != null_ && !previous.contains(global::tl_edit.ToInt()))
				created = ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
		}
		else
		{
			IntType benchTab = -1;
			if (typeStr == "cube") { benchTab = e_bench_tab_SHAPE; bench->shape_type = e_shape_type_CUBE; }
			else if (typeStr == "cone") { benchTab = e_bench_tab_SHAPE; bench->shape_type = e_shape_type_CONE; }
			else if (typeStr == "cylinder") { benchTab = e_bench_tab_SHAPE; bench->shape_type = e_shape_type_CYLINDER; }
			else if (typeStr == "sphere") { benchTab = e_bench_tab_SHAPE; bench->shape_type = e_shape_type_SPHERE; }
			else if (typeStr == "surface") { benchTab = e_bench_tab_SHAPE; bench->shape_type = e_shape_type_SURFACE; }
			else if (typeStr == "camera") { benchTab = e_bench_tab_CAMERA; }
			else if (typeStr == "point_light" || typeStr == "pointlight") { benchTab = e_bench_tab_LIGHT_SOURCE; bench->light_type = e_tl_type_POINT_LIGHT; }
			else if (typeStr == "spot_light" || typeStr == "spotlight") { benchTab = e_bench_tab_LIGHT_SOURCE; bench->light_type = e_tl_type_SPOT_LIGHT; }
			else if (typeStr == "area_light" || typeStr == "arealight") { benchTab = e_bench_tab_LIGHT_SOURCE; bench->light_type = e_tl_type_AREA_LIGHT; }
			else if (typeStr == "character" || typeStr == "char") { benchTab = e_bench_tab_CHARACTER; }
			else if (typeStr == "equipment") { benchTab = e_bench_tab_EQUIPMENT; }
			else if (typeStr == "item") { benchTab = e_bench_tab_ITEM; }
			else if (typeStr == "block") { benchTab = e_bench_tab_BLOCK; }
			else if (typeStr == "special_block" || typeStr == "spblock") { benchTab = e_bench_tab_SPECIAL_BLOCK; }
			else if (typeStr == "text") { benchTab = e_bench_tab_TEXT; }
			else if (typeStr == "path") { benchTab = e_bench_tab_PATH; }
			else if (typeStr == "particle_spawner" || typeStr == "particles") { benchTab = e_bench_tab_PARTICLE_SPAWNER; }
			else if (typeStr == "audio_track" || typeStr == "audio") { benchTab = e_bench_tab_AUDIO_TRACK; }
			else if (typeStr == "environment" || typeStr == "background") { benchTab = e_bench_tab_ENVIRONMENT; }
			else if (typeStr == "camera_effect") { benchTab = e_bench_tab_CAMERA_EFFECT; }
			else
				return MakeTextResult("Unknown object type: " + typeStr, true);

			QSet<IntType> previous = TimelineIds();

			VarType oldTab = global::_app->bench_tab;
			VarType oldPlaceNew = global::_app->setting_place_new;
			if (typeStr == "block" && args.contains("block_name") && args["block_name"].isString())
				bench->block_name = StringType(args["block_name"].toString());
			if ((typeStr == "character" || typeStr == "char") && args.contains("character_model") && args["character_model"].isString())
				bench->model_name = StringType(args["character_model"].toString());
			if (typeStr == "text" && args.contains("text") && args["text"].isString())
				bench->text = StringType(args["text"].toString());
			global::_app->bench_tab = benchTab;
			global::_app->setting_place_new = false;
			action_bench_create(ScopeAny(global::_app->id), e_bench_button_CREATE, false);
			global::_app->setting_place_new = oldPlaceNew;
			global::_app->bench_tab = oldTab;

			if (List* tlList = FindList(global::_app->project_timeline_list))
			{
				for (IntType i = 0; i < tlList->vec.size(); i++)
				{
					IntType id = tlList->vec[i].value.ToInt();
					if (!previous.contains(id))
					{
						created = ObjTypeOpt(obj_timeline, id);
						if (created)
							break;
					}
				}
			}
		}

		if (!created)
			return MakeTextResult("Failed to create object of type: " + typeStr, true);

		global::_app->project_changed = true;
		if (!folder && args.contains("name") && args["name"].isString())
		{
			created->name = StringType(args["name"].toString());
			tl_update_display_name(ScopeAny(created->id));
		}
		if (!folder && args.contains("parent_save_id") && args["parent_save_id"].isString())
		{
			tl_set_parent(ScopeAny(created->id), parent);
		}
		if (args.contains("text") && args["text"].isString() && created->type == e_tl_type_TEXT)
		{
			QJsonObject vargs;
			vargs["save_id"] = created->save_id.ToStr().QStr();
			QJsonObject v;
			v["text"] = args["text"].toString();
			vargs["values"] = v;
			QJsonObject result = ToolSetTimelineValues(vargs);
			if (result["isError"].toBool())
			{
				QString reason = result["content"].toArray()[0].toObject()["text"].toString();
				return MakeTextResult("Created " + created->save_id.ToStr().QStr() + ", but setting its values failed: " + reason, true);
			}
		}
		if (args.contains("skin_path") && args["skin_path"].isString())
		{
			IntType resId = ImportResourceFile(args["skin_path"].toString(), e_res_type_SKIN);
			if (resId != null_ && created->temp != null_)
				if (obj_template* tmp = ObjTypeOpt(obj_template, created->temp.ToInt()))
					tmp->model_tex = resId;
		}
		if (args.contains("texture_path") && args["texture_path"].isString())
		{
			IntType resId = ImportResourceFile(args["texture_path"].toString(), e_res_type_TEXTURE);
			if (resId != null_ && created->temp != null_)
				if (obj_template* tmp = ObjTypeOpt(obj_template, created->temp.ToInt()))
					tmp->shape_tex = resId;
		}
		if (args.contains("values") && args["values"].isObject())
		{
			QJsonObject vargs;
			vargs["save_id"] = created->save_id.ToStr().QStr();
			vargs["values"] = args["values"].toObject();
			if (args.contains("look_at"))
				vargs["look_at"] = args["look_at"];
			QJsonObject result = ToolSetTimelineValues(vargs);
			if (result["isError"].toBool())
			{
				QString reason = result["content"].toArray()[0].toObject()["text"].toString();
				return MakeTextResult("Created " + created->save_id.ToStr().QStr() + ", but setting its values failed: " + reason, true);
			}
		}
		else if (args.contains("look_at") && args["look_at"].isArray())
		{
			QJsonObject la;
			la["save_id"] = created->save_id.ToStr().QStr();
			la["target"] = args["look_at"];
			QJsonObject result = ToolCameraLookAt(la);
			if (result["isError"].toBool())
			{
				QString reason = result["content"].toArray()[0].toObject()["text"].toString();
				return MakeTextResult("Created " + created->save_id.ToStr().QStr() + ", but setting its values failed: " + reason, true);
			}
		}
		tl_update_list(ScopeAny(global::_app->id));
		tl_update_matrix(ScopeAny(created->id));
		project_update_counts();

		QJsonObject summary = SerializeTimelineSummary(created);
		QJsonArray childrenArr;
		CollectChildrenRecursive(created, childrenArr);
		if (!childrenArr.isEmpty())
			summary["children"] = childrenArr;
		return MakeJsonResult(summary);
	}

	QJsonObject McpServer::ToolDeleteTimeline(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		QString sid = tl->save_id.ToStr().QStr();
		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		action_tl_remove_inline(ScopeAny(global::_app->id), tl->id);
		if (save_id_find(StringType(sid)) != null_)
			return MakeTextResult("Timeline was not removed.", true);
		QJsonObject out;
		out["deleted_save_id"] = sid;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolDuplicateTimeline(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		action_tl_duplicate(ScopeAny(global::_app->id));
		if (obj_timeline* dup = ObjTypeOpt(obj_timeline, global::tl_edit.ToInt()))
			return MakeJsonResult(SerializeTimelineSummary(dup));
		return MakeTextResult("Duplicated timeline.");
	}

	QJsonObject McpServer::ToolSelectTimelines(const QJsonObject& args)
	{
		QVector<obj_timeline*> targets;
		if (args.contains("save_ids"))
		{
			if (!args["save_ids"].isArray())
				return MakeTextResult("save_ids must be an array of strings.", true);
			for (const QJsonValue& id : args["save_ids"].toArray())
			{
				if (!id.isString())
					return MakeTextResult("save_ids must be an array of strings.", true);
				VarType found = save_id_find(StringType(id.toString()));
				obj_timeline* tl = found != null_ ? ObjTypeOpt(obj_timeline, found.ToInt()) : nullptr;
				if (!tl)
					return MakeTextResult("Timeline not found: " + id.toString(), true);
				targets.append(tl);
			}
		}
		tl_deselect_all();
		int selectedCount = 0;
		for (obj_timeline* tl : targets)
		{
			if (!tl->selected)
			{
				tl_select(ScopeAny(tl->id));
				selectedCount++;
			}
		}
		app_update_tl_edit(ScopeAny(global::_app->id));
		QJsonObject out;
		out["selected_count"] = selectedCount;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolRenameTimeline(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		if (!args["new_name"].isString())
			return MakeTextResult("new_name is required.", true);
		QString newName = args["new_name"].toString();
		if (tl->name.ToStr().QStr() != newName)
		{
			QScopedValueRollback<VarType> target(global::_app->timeline_rename, VarType(tl->id));
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			action_tl_name_single(ScopeAny(global::_app->id), StringType(newName));
			global::_app->project_changed = true;
		}
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolRenameTimelines(const QJsonObject& args)
	{
		const QJsonValue input = args["targets"];
		if (!input.isArray())
			return MakeTextResult("targets must be an array.", true);
		const QJsonArray items = input.toArray();
		if (items.isEmpty() || items.size() > 256)
			return MakeTextResult("Expected 1 to 256 rename targets.", true);

		struct Target
		{
			obj_timeline* timeline;
			StringType name;
			bool changed;
		};
		QVector<Target> targets;
		targets.reserve(items.size());
		QSet<IntType> seen;
		int changed = 0;
		for (int i = 0; i < items.size(); ++i)
		{
			const QJsonObject item = items[i].toObject();
			if (item.size() != 2 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty() || !item["new_name"].isString())
				return MakeTextResult(QString("targets[%1] requires save_id and new_name strings.").arg(i), true);
			const VarType id = save_id_find(StringType(item["save_id"].toString()));
			auto* timeline = id == null_ ? nullptr : ObjTypeOpt(obj_timeline, id.ToInt());
			if (!timeline || seen.contains(timeline->id))
				return MakeTextResult(QString("targets[%1]: timeline missing or duplicated.").arg(i), true);
			seen.insert(timeline->id);
			const QString name = item["new_name"].toString();
			const bool differs = timeline->name.ToStr().QStr() != name;
			targets.push_back({timeline, StringType(name), differs});
			changed += differs;
		}

		if (changed)
		{
			const VarType history = history_save_var_start(ScopeAny(global::_app->id), ID_action_tl_name, false);
			for (const Target& target : targets)
			{
				if (!target.changed)
					continue;
				history_save_var(ScopeAny(history.ToInt()), target.timeline->id,
					target.timeline->name, target.name);
				target.timeline->name = target.name;
				tl_update_display_name(ScopeAny(target.timeline->id));
			}
			global::_app->project_changed = true;
		}

		QJsonArray results;
		for (const Target& target : targets)
			results.append(QJsonObject{{"save_id", target.timeline->save_id.ToStr().QStr()},
				{"name", target.timeline->display_name.ToStr().QStr()}, {"new_name", target.name.QStr()},
				{"changed", target.changed}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}

	static bool HasTransformModifiers(const obj_timeline* tl)
	{
		if (List* list = FindList(tl->tree_list))
			for (const auto& entry : list->vec)
				if (obj_timeline* child = ObjTypeOpt(obj_timeline, entry.value.ToInt()); child && child->type == e_tl_type_MODIFIER)
					return true;
		return false;
	}

	static bool ReparentCreatesDependency(obj_timeline* tl, IntType owner)
	{
		QSet<IntType> seen;
		QVector<IntType> pending{tl->id};
		const IntType channels[]{e_value_POS_TARGET, e_value_ROT_TARGET, e_value_SCALE_TARGET,
			e_value_LOOK_AT_TARGET, e_value_PATH_OBJ, e_value_BEND_IK_TARGET, e_value_IK_TARGET, e_value_IK_TARGET_ANGLE,
			e_value_COPY_BEND_TARGET};
		auto collect = [&](const auto& values) {
			for (const IntType channel : channels)
			{
				const VarType value = values.Value(channel);
				if (value != null_ && ObjTypeOpt(obj_timeline, value.ToInt()))
					pending.append(value.ToInt());
			}
		};
		for (int i = 0; i < pending.size(); ++i)
		{
			const IntType id = pending[i];
			if (id == owner)
				return true;
			if (seen.contains(id))
				continue;
			seen.insert(id);
			obj_timeline* item = ObjTypeOpt(obj_timeline, id);
			if (!item)
				continue;
			if (item->parent != null_ && item->parent != global::_app->id)
				pending.append(item->parent.ToInt());
			collect(item->value);
			collect(item->value_default);
			if (List* children = FindList(item->tree_list))
				for (const auto& entry : children->vec)
				{
					obj_timeline* modifier = ObjTypeOpt(obj_timeline, entry.value.ToInt());
					if (!modifier || modifier->type != e_tl_type_MODIFIER)
						continue;
					collect(modifier->value);
					collect(modifier->value_default);
					if (List* keys = FindList(modifier->keyframe_list))
						for (const auto& key : keys->vec)
							if (obj_keyframe* kf = ObjTypeOpt(obj_keyframe, key.value.ToInt()))
								collect(kf->value);
				}
		}
		return false;
	}

	static bool ReparentTranslation(VarType parent, double (&offset)[3])
	{
		if (parent == global::_app->id)
			return true;
		obj_timeline* tl = ObjTypeOpt(obj_timeline, parent.ToInt());
		if (!tl || tl->type != e_tl_type_FOLDER || tl->parent != global::_app->id ||
			tl->animation_layer_track || HasTransformModifiers(tl) ||
			(tl->animated && ds_list_size(tl->keyframe_list) > 1))
			return false;
		if (tl->animated && ds_list_size(tl->keyframe_list) == 1)
		{
			obj_keyframe* key = ObjTypeOpt(obj_keyframe, DsList(tl->keyframe_list).Value(0).ToInt());
			if (!key || key->position != 0)
				return false;
		}
		for (IntType axis = 0; axis < 3; ++axis)
		{
			if (tl->value.Value(e_value_ROT_X + axis) != 0 ||
				tl->value.Value(e_value_SCA_X + axis) != 1 ||
				tl->rot_point_render.Value(axis) != 0)
				return false;
			offset[axis] = tl->world_pos.Value(axis).ToReal();
			if (!std::isfinite(offset[axis]))
				return false;
		}
		return true;
	}

	QJsonObject McpServer::ToolSetTimelineParent(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		if (!args["parent_save_id"].isString() || (args.contains("space") && !args["space"].isString()))
			return MakeTextResult("Specify a parent save_id or 'root' and optional space.", true);
		const QString psid = args["parent_save_id"].toString();
		const QString space = args["space"].toString("local");
		if (space != "local" && space != "world")
			return MakeTextResult("space must be local or world.", true);
		VarType newParent = (psid == "root" || psid.isEmpty()) ? VarType(global::_app->id) : save_id_find(StringType(psid));
		obj_timeline* parent = newParent == global::_app->id || newParent == null_ ? nullptr :
			ObjTypeOpt(obj_timeline, newParent.ToInt());
		if (newParent != global::_app->id && (!parent || parent->type == e_tl_type_MODIFIER ||
			!parent->value_type.IntValue(e_value_type_HIERARCHY)))
			return MakeTextResult("Parent must be a timeline that supports hierarchy.", true);
		if (tl->parent == newParent)
			return MakeJsonResult(SerializeTimelineSummary(tl));
		if (tl->lock || tl->type == e_tl_type_MODIFIER || tl->type == e_tl_type_CAMERA_EFFECT ||
			tl->part_of != null_ || global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing || global::history_undo || global::history_redo)
			return MakeTextResult("Timeline must be unlocked, independently parentable, and the editor must be idle.", true);
		if (tl->id == newParent || tl_has_child(ScopeAny(tl->id), newParent) ||
			(parent && ReparentCreatesDependency(parent, tl->id)))
			return MakeTextResult("Reparenting would create a hierarchy or constraint dependency cycle.", true);
		const VarType placement = tl_get_parent_action(ScopeAny(tl->id), newParent);
		if (!args.contains("space") && is_array(placement) &&
			(placement.Arr().Size() > 1 || placement.Value(0) != newParent))
			return MakeTextResult("This parent uses automatic Minecraft placement. Use native placement UI or explicitly choose local to retain authored transforms.", true);

		ArrType positions;
		if (space == "world")
		{
			double oldOffset[3]{}, newOffset[3]{};
			if ((tl->type != e_tl_type_FOLDER && !type_is_shape(tl->type)) ||
				tl->animation_layer_track || HasTransformModifiers(tl) || !(tl->inherit_position > 0) ||
				!ReparentTranslation(tl->parent, oldOffset) || !ReparentTranslation(newParent, newOffset))
				return MakeTextResult("World preservation requires a shape or controller without modifiers or layers and root or static translation-only controller parents.", true);
			auto shifted = [&](const VarType& values) {
				double xyz[3];
				for (IntType axis = 0; axis < 3; ++axis)
				{
					xyz[axis] = values.Value(e_value_POS_X + axis).ToReal() + oldOffset[axis] - newOffset[axis];
					if (!std::isfinite(xyz[axis]) || std::abs(xyz[axis]) > no_limit)
						return false;
				}
				positions.Append(point3D(xyz[0], xyz[1], xyz[2]));
				return true;
			};
			if (!shifted(tl->value) || !shifted(tl->value_default))
				return MakeTextResult("World-preserving position exceeds the native range.", true);
			if (List* keys = FindList(tl->keyframe_list))
				for (const auto& key : keys->vec)
				{
					obj_keyframe* kf = ObjTypeOpt(obj_keyframe, key.value.ToInt());
					if (!kf || !shifted(kf->value))
						return MakeTextResult("Invalid or out-of-range position key.", true);
				}
		}

		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		if (!action_tl_parent_explicit(ScopeAny(global::_app->id), tl->id, newParent, positions))
			return MakeTextResult("Failed to link native timeline.", true);
		global::_app->project_changed = true;
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolSetRendererVisibility(const QJsonObject& args)
	{
		if (args.size() != 2 || !args["renderer"].isString() || !args["targets"].isArray() ||
			args["targets"].toArray().isEmpty() || args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Specify a renderer and 1 to 256 explicit timeline targets.", true);
		const QString name = args["renderer"].toString();
		IntType renderer;
		if (name == "quick") renderer = e_renderer_QUICK;
		else if (name == "standard") renderer = e_renderer_STANDARD;
		else if (name == "realistic") renderer = e_renderer_REALISTIC;
		else return MakeTextResult("Renderer must be quick, standard or realistic.", true);
		if (global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing || global::history_undo || global::history_redo)
			return MakeTextResult("Finish the active editor operation first.", true);

		struct Target
		{
			obj_timeline* timeline;
			bool visible;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const QJsonValue& value : args["targets"].toArray())
		{
			const QJsonObject item = value.toObject();
			if (!value.isObject() || item.size() != 2 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty() || item["save_id"].toString().size() > 256 || !item["visible"].isBool())
				return MakeTextResult("Each target requires save_id and a boolean visible.", true);
			auto* timeline = FindTimelineByArg(item);
			if (!timeline || timeline->lock > 0 || seen.contains(timeline->id) || timeline->mode_visible.Size() <= renderer)
				return MakeTextResult("Choose distinct unlocked timelines with native renderer flags.", true);
			seen.insert(timeline->id);
			const bool visible = item["visible"].toBool();
			const bool differs = bool(timeline->mode_visible.Value(renderer)) != visible;
			targets.push_back({timeline, visible, differs});
			changed += differs;
		}
		if (changed)
		{
			const VarType history = history_save_var_start(ScopeAny(global::_app->id), ID_action_tl_mode_visible, false);
			idVar(history, mode_renderer) = renderer;
			for (const auto& target : targets)
			{
				if (!target.changed)
					continue;
				const BoolType value = target.visible;
				history_save_var(ScopeAny(history.ToInt()), target.timeline->id, target.timeline->mode_visible.Value(renderer), value);
				target.timeline->mode_visible[renderer] = value;
			}
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		QJsonArray results;
		for (const auto& target : targets)
			results.append(QJsonObject{{"save_id", target.timeline->save_id.ToStr().QStr()},
				{"visible", target.visible}, {"changed", target.changed}});
		return MakeJsonResult(QJsonObject{{"renderer", name}, {"changed", changed}, {"targets", results}});
	}

	QJsonObject McpServer::ToolSetTimelineFlags(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		for (const QString& key : {QString("hide"), QString("lock"), QString("ghost")})
			if (args.contains(key) && !args[key].isBool())
				return MakeTextResult(key + " must be a boolean.", true);

		auto setFlag = [&](const QString& key, VarType& flag, IntType script)
		{
			if (!args.contains(key))
				return false;
			BoolType enabled = args[key].toBool();
			if (BoolType(flag) == enabled)
				return false;
			VarType hobj = history_save_var_start(ScopeAny(global::_app->id), script, false);
			history_save_var(ScopeAny(hobj.ToInt()), tl->id, flag, enabled);
			flag = enabled;
			return true;
		};

		bool hideChanged = setFlag("hide", tl->hide, ID_action_tl_hide);
		bool lockChanged = setFlag("lock", tl->lock, ID_action_tl_lock);
		bool ghostChanged = setFlag("ghost", tl->ghost, ID_action_tl_ghost);
		if (hideChanged)
		{
			if (tl->type == e_tl_type_MODIFIER)
				tl_modifier_apply(tl->parent);
			render_world_changed();
		}
		if (hideChanged || lockChanged || ghostChanged)
		{
			global::_app->project_changed = true;
			view_changed();
		}
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolSetRotationPivot(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		const bool supported = tl->value_type.IntValue(e_value_type_ROT_POINT) > 0 &&
			tl->value_type.IntValue(e_value_type_TRANSFORM_ROT) > 0;
		auto vec = [](const VarType& p) {
			return QJsonArray{p.Value(X_).ToReal(), p.Value(Y_).ToReal(), p.Value(Z_).ToReal()};
		};
		auto result = [&]() {
			QJsonObject out{{"save_id", tl->save_id.ToStr().QStr()}, {"supported", supported}};
			if (supported)
			{
				out["position"] = vec(tl->rot_point);
				out["effective_position"] = vec(tl->rot_point_render);
				out["enabled"] = tl->rot_point_custom > 0;
				out["template_pivot_available"] = tl->temp != null_ && tl->part_of == null_;
			}
			return MakeJsonResult(out);
		};
		const bool setPosition = args.contains("position");
		const bool setEnabled = args.contains("enabled");
		if (!setPosition && !setEnabled)
			return result();
		if (!supported || tl->lock || global::frame_inline_target != null_ ||
			global::_app->window_state != "" || global::_app->window_busy != "" ||
			global::_app->timeline_playing || global::history_undo || global::history_redo)
			return MakeTextResult("Timeline must support rotation pivots, be unlocked, and the editor must be idle.", true);
		if ((setEnabled && !args["enabled"].isBool()) ||
			(setPosition && (!IsNumericPoint(args["position"], 3) || (setEnabled && !args["enabled"].toBool()))))
			return MakeTextResult("position requires three native coordinates and an enabled override.", true);
		const bool enabled = setEnabled ? args["enabled"].toBool() : true;
		VarType point = tl->rot_point;
		if (setPosition)
		{
			const QJsonArray values = args["position"].toArray();
			for (const QJsonValue& component : values)
				if (!std::isfinite(component.toDouble()) || std::abs(component.toDouble()) > no_limit)
					return MakeTextResult("Rotation pivot coordinate is outside the native range.", true);
			point = point3D(values[0].toDouble(), values[1].toDouble(), values[2].toDouble());
		}
		const bool pointChanged = setPosition && vec(point) != vec(tl->rot_point);
		const bool flagChanged = enabled != bool(tl->rot_point_custom > 0);
		if (!pointChanged && !flagChanged)
			return result();

		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		const ScopeAny app(global::_app->id);
		if (pointChanged)
		{
			const VarType history = history_save_var_start(app, ID_action_tl_rotpoint_all, false);
			history_save_var(ScopeAny(history.ToInt()), tl->id, tl->rot_point, point);
			tl->rot_point = point;
		}
		if (flagChanged)
		{
			const VarType history = history_save_var_start(app, ID_action_tl_rotpoint_custom, false);
			history_save_var(ScopeAny(history.ToInt()), tl->id, tl->rot_point_custom, VarType(enabled));
			tl->rot_point_custom = enabled;
		}
		tl_update_rot_point(ScopeAny(tl->id));
		tl_update_matrix(ScopeAny(global::_app->id));
		global::_app->project_changed = true;
		view_changed();
		return result();
	}

	QJsonObject McpServer::ToolSetLightFalloff(const QJsonObject& args)
	{
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Finish the active editor operation first.", true);
		if (args.size() != 1 || !args["targets"].isArray() || args["targets"].toArray().isEmpty() ||
			args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 explicit light falloff targets.", true);
		struct Target
		{
			obj_timeline* light;
			bool inverseSquare;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const auto& value : args["targets"].toArray())
		{
			const auto item = value.toObject();
			const QString mode = item["mode"].toString();
			if (item.size() != 2 || !item["save_id"].isString() || item["save_id"].toString().isEmpty() ||
				item["save_id"].toString().size() > 256 || (mode != "legacy" && mode != "inverse_square"))
				return MakeTextResult("Each target needs save_id and legacy or inverse_square falloff.", true);
			auto* light = FindTimelineByArg(item);
			if (!light || !type_is_light(light->type) || light->lock > 0 || seen.contains(light->id))
				return MakeTextResult("Choose distinct unlocked point, spot or area lights.", true);
			seen.insert(light->id);
			const bool inverse = mode == "inverse_square";
			const bool differs = bool(light->realistic_falloff > 0) != inverse;
			targets.push_back({light, inverse, differs});
			changed += differs;
		}
		if (changed)
		{
			const VarType history = history_save_var_start(ScopeAny(global::_app->id), ID_action_tl_realistic_falloff, false);
			for (const auto& target : targets)
			{
				if (!target.changed)
					continue;
				const BoolType value = target.inverseSquare;
				history_save_var(ScopeAny(history.ToInt()), target.light->id, target.light->realistic_falloff, value);
				target.light->realistic_falloff = value;
			}
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		QJsonArray rows;
		for (const auto& target : targets)
			rows.append(QJsonObject{{"save_id", target.light->save_id.ToStr().QStr()},
				{"mode", target.inverseSquare ? "inverse_square" : "legacy"}, {"changed", target.changed}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"targets", rows}});
	}

	QJsonObject McpServer::ToolSetLightShadows(const QJsonObject& args)
	{
		if (args.size() != 1 || !args["targets"].isArray() || args["targets"].toArray().isEmpty() ||
			args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Expected 1 to 256 explicit light shadow targets.", true);
		if (global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing ||
			global::history_undo || global::history_redo)
			return MakeTextResult("Finish the active editor operation first.", true);

		struct Target
		{
			obj_timeline* light;
			bool shadows;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const QJsonValue& value : args["targets"].toArray())
		{
			const QJsonObject item = value.toObject();
			if (!value.isObject() || item.size() != 2 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty() || item["save_id"].toString().size() > 256 ||
				!item["shadows"].isBool())
				return MakeTextResult("Each target requires save_id and a boolean shadows.", true);
			auto* light = FindTimelineByArg(item);
			if (!light || !type_is_light(light->type) || light->lock > 0 || seen.contains(light->id))
				return MakeTextResult("Choose distinct unlocked point, spot or area lights.", true);
			seen.insert(light->id);
			const bool shadows = item["shadows"].toBool();
			const bool differs = bool(light->shadows > 0) != shadows;
			targets.push_back({light, shadows, differs});
			changed += differs;
		}

		if (changed)
		{
			const VarType history = history_save_var_start(ScopeAny(global::_app->id), ID_action_tl_shadows, false);
			for (const auto& target : targets)
			{
				if (!target.changed)
					continue;
				const BoolType value = target.shadows;
				history_save_var(ScopeAny(history.ToInt()), target.light->id, target.light->shadows, value);
				target.light->shadows = value;
			}
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		QJsonArray results;
		for (const auto& target : targets)
			results.append(QJsonObject{{"save_id", target.light->save_id.ToStr().QStr()},
				{"casts_shadows", target.shadows}, {"changed", target.changed}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"targets", results}});
	}

	static bool ApplyLightChannels(obj_timeline* light, obj_keyframe* key, ArrType vids, ArrType previous, ArrType next)
	{
		const bool changed = vids.Size() > 0;
		if (changed)
		{
			const IntType index = key ? ds_list_find_index(light->keyframe_list, key->id) : -1;
			if (key && index < 0)
				return false;
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_tl_value_set);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->par_script = ID_tl_value_set;
			history->tl_set_amount = key ? 0 : 1;
			history->kf_add_amount = 0;
			history->kf_set_amount = key ? 1 : 0;
			history->value = vids;
			history->par_set_amount = vids.Size();
			history->par_set_n = vids.Size();
			if (key)
			{
				history->kf_set_tl_save_id.Append(save_id_get(light->id));
				history->kf_set_index.Append(index);
				history->kf_set_created.Append(false);
				history->kf_set_old_value.Append(previous);
				history->kf_set_new_value.Append(next);
			}
			else
			{
				history->tl_set_save_id.Append(save_id_get(light->id));
				history->tl_set_animated.Append(false);
				history->tl_set_old_value.Append(previous);
				history->tl_set_new_value.Append(next);
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			project_update_counts();
			render_world_changed();
			view_changed();
		}
		return true;
	}

	QJsonObject McpServer::ToolConfigureLightBeam(const QJsonObject& args)
	{
		if (!args["save_id"].isString() || args["save_id"].toString().isEmpty())
			return MakeTextResult("Specify a point, spot or area light.", true);
		auto* light = FindTimelineByArg(args);
		if (!light || !type_is_light(light->type))
			return MakeTextResult("Choose a point, spot or area light.", true);
		RealType frame = global::_app->timeline_marker.ToReal();
		obj_keyframe* key = nullptr;
		if (args.contains("frame") && (!light->animated || !ReadFrame(args, frame, true) || !(key = FindKeyframe(light, frame))))
			return MakeTextResult("Choose an existing animated light keyframe.", true);

		const bool area = light->type == e_tl_type_AREA_LIGHT;
		const bool disk = area && light->area_disk > 0;
		const bool spot = light->type == e_tl_type_SPOT_LIGHT;
		struct Field { const char* name; IntType channel; bool enabled; double minimum, maximum; };
		const Field fields[]{
			{"range", e_value_LIGHT_RANGE, true, 0, no_limit},
			{"size", e_value_LIGHT_SIZE, !area, 0, no_limit},
			{"width", e_value_LIGHT_AREA_SIZE_X, area && !disk, 0, no_limit},
			{"height", e_value_LIGHT_AREA_SIZE_Z, area && !disk, 0, no_limit},
			{"diameter", e_value_LIGHT_AREA_SIZE_X, disk, 0, no_limit},
			{"fade", e_value_LIGHT_FADE_SIZE, light->realistic_falloff <= 0, 0, 1},
			{"spot_radius", e_value_LIGHT_SPOT_RADIUS, spot, 1, 150},
			{"spot_sharpness", e_value_LIGHT_SPOT_SHARPNESS, spot, 0, 1}};
		const auto& current = key ? key->value : light->value;
		ArrType vids, previous, next;
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
		{
			if (it.key() == "save_id" || it.key() == "frame")
				continue;
			const Field* field = nullptr;
			for (const auto& candidate : fields)
				if (candidate.enabled && it.key() == candidate.name)
				{
					field = &candidate;
					break;
				}
			if (!field)
				return MakeTextResult("Beam field unavailable for this light type, shape or falloff: " + it.key(), true);
			if (!ClipEditorIdle() || load_active() || light->lock || (light->animated && !key))
				return MakeTextResult("Choose an unlocked static light or an existing animated keyframe in an idle editor.", true);
			const double value = it.value().toDouble();
			if (!it.value().isDouble() || !std::isfinite(value) || value < field->minimum || value > field->maximum)
				return MakeTextResult("Beam value outside supported range: " + it.key(), true);
			const VarType nextValue = RealType(std::round(value * 100000.0) / 100000.0);
			if (tl_value_clamp_constraint(ScopeAny(light->id), field->channel, tl_value_clamp(field->channel, nextValue)) != nextValue)
				return MakeTextResult("Beam value outside native limits: " + it.key(), true);
			if (nextValue != current.Value(field->channel))
			{
				vids.Append(field->channel);
				previous.Append(current.Value(field->channel));
				next.Append(nextValue);
			}
		}
		const bool changed = vids.Size() > 0;
		if (!ApplyLightChannels(light, key, vids, previous, next))
			return MakeTextResult("Light keyframe missing from native list.", true);
		const auto& result = key ? key->value : light->value;
		QJsonObject beam;
		for (const auto& field : fields)
			if (field.enabled)
				beam[field.name] = result.Value(field.channel).ToReal();
		return MakeJsonResult(QJsonObject{{"save_id", light->save_id.ToStr().QStr()}, {"frame", frame},
			{"existing_keyframe", key != nullptr}, {"changed", changed}, {"beam", beam}});
	}

	QJsonObject McpServer::ToolConfigureLightGobo(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "frame" && it.key() != "texture_save_id" &&
				it.key() != "offset" && it.key() != "repeat")
				return MakeTextResult("Unknown projected gobo field.", true);
		if (!args["save_id"].isString() || args["save_id"].toString().isEmpty())
			return MakeTextResult("Specify a spot or area light.", true);
		auto* light = FindTimelineByArg(args);
		if (!light || (light->type != e_tl_type_SPOT_LIGHT && light->type != e_tl_type_AREA_LIGHT))
			return MakeTextResult("Goboes require a spot or area light.", true);
		const bool edit = args.contains("texture_save_id") || args.contains("offset") || args.contains("repeat");
		RealType frame = global::_app->timeline_marker.ToReal();
		obj_keyframe* key = nullptr;
		if (args.contains("frame"))
		{
			if (!light->animated || !ReadFrame(args, frame, true) || !(key = FindKeyframe(light, frame)))
				return MakeTextResult("Choose an existing animated light keyframe.", true);
		}
		if (edit && (!ClipEditorIdle() || load_active() || light->lock || (light->animated && !key)))
			return MakeTextResult("Choose an unlocked static light or an existing animated keyframe in an idle editor.", true);

		const IntType channels[]{e_value_TEXTURE_OBJ, e_value_LIGHT_SPOT_GOBO_H_OFFSET, e_value_LIGHT_SPOT_GOBO_V_OFFSET,
			e_value_LIGHT_SPOT_GOBO_H_REPEAT, e_value_LIGHT_SPOT_GOBO_V_REPEAT};
		const auto& current = key ? key->value : light->value;
		std::array<VarType, 5> values;
		for (int n = 0; n < 5; ++n)
			values[n] = current.Value(channels[n]);
		if (args.contains("texture_save_id"))
		{
			if (args["texture_save_id"].isNull())
				values[0] = null_;
			else
			{
				if (!args["texture_save_id"].isString() || args["texture_save_id"].toString().isEmpty())
					return MakeTextResult("Choose a ready texture save_id or null.", true);
				const auto found = save_id_find(StringType(args["texture_save_id"].toString()));
				auto* resource = found == null_ ? nullptr : ObjTypeOpt(obj_resource, found.ToInt());
				if (!resource || resource->type != e_res_type_TEXTURE || !resource->ready || resource->texture <= 0)
					return MakeTextResult("A ready imported texture is required.", true);
				values[0] = resource->id;
			}
		}
		const char* fields[]{"offset", "repeat"};
		for (int group = 0; group < 2; ++group)
		{
			if (!args.contains(fields[group]))
				continue;
			const auto pair = args[fields[group]].toArray();
			if (!IsNumericPoint(args[fields[group]], 2))
				return MakeTextResult("Provide two numeric offset or repeat values.", true);
			for (int axis = 0; axis < 2; ++axis)
			{
				const double value = pair[axis].toDouble();
				if (!std::isfinite(value) || (group == 1 && value < 0))
					return MakeTextResult("Offsets must be finite and repeats finite nonnegative.", true);
				values[1 + group * 2 + axis] = RealType(value);
			}
		}

		ArrType vids, previous, next;
		for (int n = 0; n < 5; ++n)
			if (values[n] != current.Value(channels[n]))
			{
				if (tl_value_clamp_constraint(ScopeAny(light->id), channels[n], tl_value_clamp(channels[n], values[n])) != values[n])
					return MakeTextResult("Gobo value is outside native limits.", true);
				vids.Append(channels[n]);
				previous.Append(tl_value_get_save_id(channels[n], current.Value(channels[n])));
				next.Append(tl_value_get_save_id(channels[n], values[n]));
			}
		const bool changed = vids.Size() > 0;
		if (!ApplyLightChannels(light, key, vids, previous, next))
			return MakeTextResult("Light keyframe missing from native list.", true);
		const auto& result = key ? key->value : light->value;
		const VarType texture = result.Value(channels[0]);
		const auto* resource = texture == null_ ? nullptr : ObjTypeOpt(obj_resource, texture.ToInt());
		return MakeJsonResult(QJsonObject{{"save_id", light->save_id.ToStr().QStr()}, {"frame", frame},
			{"existing_keyframe", key != nullptr}, {"changed", changed},
			{"texture_save_id", resource ? QJsonValue(resource->save_id.ToStr().QStr()) : QJsonValue(QJsonValue::Null)},
			{"texture_ready", resource && resource->ready && resource->texture > 0},
			{"offset", QJsonArray{result.Value(channels[1]).ToReal(), result.Value(channels[2]).ToReal()}},
			{"repeat", QJsonArray{result.Value(channels[3]).ToReal(), result.Value(channels[4]).ToReal()}}});
	}

	QJsonObject McpServer::ToolSetAreaLightShape(const QJsonObject& args)
	{
		if (args.size() != 2 || !args["save_id"].isString() || args["save_id"].toString().isEmpty() || !args["shape"].isString())
			return MakeTextResult("Specify an area light save_id and rectangle or disk shape.", true);
		const QString shape = args["shape"].toString();
		if (shape != "rectangle" && shape != "disk")
			return MakeTextResult("Area light shape must be rectangle or disk.", true);
		if (global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing)
			return MakeTextResult("Finish the active editor operation first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || tl->type != e_tl_type_AREA_LIGHT || tl->lock > 0)
			return MakeTextResult("Choose an unlocked area light.", true);
		const bool changed = area_disk_apply(tl, shape == "disk");
		return MakeJsonResult(QJsonObject{{"save_id", tl->save_id.ToStr().QStr()}, {"shape", shape}, {"changed", changed}});
	}

	QJsonObject McpServer::ToolSetTimelineValues(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);

		if (args.contains("values") && !args["values"].isObject())
			return MakeTextResult("values must be an object.", true);
		if (args.contains("text") && !args["text"].isString())
			return MakeTextResult("text must be a string.", true);
		QJsonObject valuesObj = args["values"].toObject();
		QJsonArray applied;
		QJsonArray unknown;

		if (args.contains("ease_in") && !IsNumericPoint(args["ease_in"], 2))
			return MakeTextResult("ease_in must contain two numbers.", true);
		if (args.contains("ease_out") && !IsNumericPoint(args["ease_out"], 2))
			return MakeTextResult("ease_out must contain two numbers.", true);
		if (args.contains("look_at") && (!IsNumericPoint(args["look_at"], 3) || tl->parent != global::_app->id))
			return MakeTextResult("look_at requires a root timeline and three target coordinates.", true);

		if (args.contains("text") && args["text"].isString() && !valuesObj.contains("text"))
			valuesObj["text"] = args["text"].toString();

		// Optional bezier ease_in: [x, y] and ease_out: [x, y]
		if (args.contains("ease_in") && args["ease_in"].isArray() && args["ease_in"].toArray().size() >= 2)
		{
			QJsonArray ei = args["ease_in"].toArray();
			valuesObj["transition"] = "bezier";
			valuesObj["ease_in_x"] = ei[0].toDouble();
			valuesObj["ease_in_y"] = ei[1].toDouble();
		}
		if (args.contains("ease_out") && args["ease_out"].isArray() && args["ease_out"].toArray().size() >= 2)
		{
			QJsonArray eo = args["ease_out"].toArray();
			valuesObj["transition"] = "bezier";
			valuesObj["ease_out_x"] = eo[0].toDouble();
			valuesObj["ease_out_y"] = eo[1].toDouble();
		}

		const bool lookAt = args.contains("look_at");
		if (lookAt)
		{
			valuesObj["rot_x"] = 0.0;
			valuesObj["rot_z"] = 0.0;
		}

		QList<QPair<IntType, VarType>> edits;
		for (auto it = valuesObj.begin(); it != valuesObj.end(); ++it)
		{
			IntType vid = FindListIndexCI(global::value_name_list, it.key());
			if (vid < 0)
			{
				unknown.append(it.key());
				continue;
			}
			VarType gval;
			if (!JsonToGmlVar(vid, it.value(), gval))
				return MakeTextResult("Invalid value for " + it.key(), true);
			edits.append(qMakePair(vid, gval));
			applied.append(it.key());
		}
		if (!unknown.isEmpty())
		{
			QJsonObject out;
			out["unknown"] = unknown;
			return MakeJsonResult(out, true);
		}
		if (edits.isEmpty())
			return MakeTextResult("No values provided.", true);

		// Optional look_at: [x, y, z] auto-computes rot_x & rot_z
		if (lookAt)
		{
			QJsonArray tgt = args["look_at"].toArray();
			if (args.contains("frame"))
			{
				action_tl_play_break(ScopeAny(global::_app->id));
				global::_app->timeline_marker = frame;
				tl_update_values(ScopeAny(tl->id));
			}
			double cx = tl->value.Value(e_value_POS_X).ToReal();
			double cy = tl->value.Value(e_value_POS_Y).ToReal();
			double cz = tl->value.Value(e_value_POS_Z).ToReal();
			for (auto it = valuesObj.begin(); it != valuesObj.end(); ++it)
			{
				if (it.key().compare("pos_x", Qt::CaseInsensitive) == 0) cx = it.value().toDouble(cx);
				if (it.key().compare("pos_y", Qt::CaseInsensitive) == 0) cy = it.value().toDouble(cy);
				if (it.key().compare("pos_z", Qt::CaseInsensitive) == 0) cz = it.value().toDouble(cz);
			}
			double rx = 0.0, rz = 0.0;
			ComputeLookAtAngles(cx, cy, cz, tgt[0].toDouble(), tgt[1].toDouble(), tgt[2].toDouble(), rx, rz);
			for (int i = 0; i < edits.size(); i++)
			{
				if (applied[i].toString() == "rot_x")
					edits[i].second = RealType(rx);
				else if (applied[i].toString() == "rot_z")
					edits[i].second = RealType(rz);
			}
		}

		if (!ApplyTimelineEdits(tl, frame, args.contains("frame") || tl->animated, edits))
			return MakeTextResult("Failed to create keyframe.", true);

		QJsonObject out;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["frame"] = global::_app->timeline_marker.ToReal();
		out["applied"] = applied;
		if (!unknown.isEmpty())
			out["unknown"] = unknown;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetLightOutputKeys(const QJsonObject& args)
	{
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Finish the active editor operation first.", true);
		if (args.size() != 1 || !args["targets"].isArray() || args["targets"].toArray().isEmpty() ||
			args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 existing light keyframes.", true);
		const IntType channels[]{e_value_LIGHT_STRENGTH, e_value_LIGHT_VOLUME_STRENGTH, e_value_LIGHT_SPECULAR_STRENGTH, e_value_LIGHT_COLOR};
		const char* fields[]{"strength", "volume_strength", "specular_strength", "color"};
		struct Target
		{
			obj_timeline* light;
			obj_keyframe* key;
			IntType index;
			std::array<VarType, 4> before, after;
			bool changed = false;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		std::array<bool, 4> changedChannels{};
		int changed = 0;
		for (const auto& value : args["targets"].toArray())
		{
			const QJsonObject item = value.toObject();
			RealType frame;
			if (!value.isObject() || item.size() < 3 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty() || item["save_id"].toString().size() > 256 ||
				!ReadFrame(item, frame, true) || (item.contains("color") && item.contains("kelvin")))
				return MakeTextResult("Each target requires save_id, frame and at least one output value; choose RGB or Kelvin.", true);
			for (auto it = item.constBegin(); it != item.constEnd(); ++it)
				if (it.key() != "save_id" && it.key() != "frame" && it.key() != "strength" &&
					it.key() != "volume_strength" && it.key() != "specular_strength" && it.key() != "color" && it.key() != "kelvin")
					return MakeTextResult("Unknown light output field.", true);
			auto* light = FindTimelineByArg(item);
			if (!light || !type_is_light(light->type) || !light->animated || light->lock)
				return MakeTextResult("Choose unlocked animated point, spot or area lights.", true);
			auto* key = FindKeyframe(light, frame);
			if (!key || seen.contains(key->id))
				return MakeTextResult("Light keyframe is missing or duplicated.", true);
			const IntType index = ds_list_find_index(light->keyframe_list, key->id);
			if (index < 0)
				return MakeTextResult("Light keyframe not in native list.", true);
			seen.insert(key->id);
			Target target{light, key, index, {}, {}, false};
			for (int n = 0; n < 4; ++n)
			{
				target.before[n] = key->value.Value(channels[n]);
				target.after[n] = target.before[n];
				if (!item.contains(fields[n]) && !(n == 3 && item.contains("kelvin")))
					continue;
				if (n == 3)
				{
					IntType color;
					if (item.contains("kelvin"))
					{
						if (!item["kelvin"].isDouble() || !light_temperature_rgb(item["kelvin"].toDouble(), color))
							return MakeTextResult("Kelvin must be between 1000 and 20000.", true);
					}
					else
					{
						const QString hex = item["color"].toString();
						if (!item["color"].isString() || hex.size() != 7 || !hex.startsWith('#') ||
							(color = ParseColorValue(item["color"], -1)) < 0)
							return MakeTextResult("Color must be #RRGGBB.", true);
					}
					target.after[n] = color;
				}
				else
				{
					const double number = item[fields[n]].toDouble(-1);
					if (!item[fields[n]].isDouble() || !std::isfinite(number) || number < 0)
						return MakeTextResult("Light strengths must be finite nonnegative numbers.", true);
					target.after[n] = RealType(number);
				}
				if (tl_value_clamp_constraint(ScopeAny(light->id), channels[n],
					tl_value_clamp(channels[n], target.after[n])) != target.after[n])
					return MakeTextResult("Light output is outside native value limits.", true);
				if (target.before[n] != target.after[n])
				{
					target.changed = true;
					changedChannels[n] = true;
				}
			}
			changed += target.changed;
			targets.push_back(std::move(target));
		}
		if (changed)
		{
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_tl_value_set);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->par_script = ID_tl_value_set;
			history->tl_set_amount = 0;
			history->kf_add_amount = 0;
			history->kf_set_amount = changed;
			ArrType vids;
			for (int n = 0; n < 4; ++n)
				if (changedChannels[n])
					vids.Append(channels[n]);
			history->value = vids;
			history->par_set_amount = vids.Size();
			history->par_set_n = vids.Size();
			for (const auto& target : targets)
			{
				if (!target.changed)
					continue;
				history->kf_set_tl_save_id.Append(save_id_get(target.light->id));
				history->kf_set_index.Append(target.index);
				history->kf_set_created.Append(false);
				ArrType previous, next;
				for (int n = 0; n < 4; ++n)
					if (changedChannels[n])
					{
						previous.Append(target.before[n]);
						next.Append(target.after[n]);
					}
				history->kf_set_old_value.Append(previous);
				history->kf_set_new_value.Append(next);
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		QJsonArray rows;
		for (const auto& target : targets)
			rows.append(QJsonObject{{"save_id", target.light->save_id.ToStr().QStr()}, {"frame", target.key->position.ToReal()},
				{"changed", target.changed}, {"strength", target.key->value.Value(channels[0]).ToReal()},
				{"volume_strength", target.key->value.Value(channels[1]).ToReal()},
				{"specular_strength", target.key->value.Value(channels[2]).ToReal()},
				{"color", ColorToHex(target.key->value.Value(channels[3]).ToInt())}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", rows}});
	}

	QJsonObject McpServer::ToolSetLightTemperature(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "kelvin" && it.key() != "frame")
				return MakeTextResult("Unknown light temperature argument: " + it.key(), true);
		if (!args.value("save_id").isString() || args.value("save_id").toString().isEmpty())
			return MakeTextResult("A light save_id is required.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || !type_is_light(tl->type))
			return MakeTextResult("Point, spot or area light timeline not found.", true);
		const QJsonValue value = args.value("kelvin");
		const RealType kelvin = value.toDouble();
		IntType color;
		if (!value.isDouble() || !light_temperature_rgb(kelvin, color))
			return MakeTextResult("kelvin must be between 1000 and 20000.", true);
		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		const bool keyframe = args.contains("frame") || tl->animated;
		const obj_keyframe* existing = keyframe ? FindKeyframe(tl, frame) : nullptr;
		const bool unchanged = keyframe ? (existing && existing->value.Value(e_value_LIGHT_COLOR) == color) :
			tl->value.Value(e_value_LIGHT_COLOR) == color;
		if (!unchanged)
		{
			QList<QPair<IntType, VarType>> edits;
			edits.append(qMakePair(IntType(e_value_LIGHT_COLOR), VarType(color)));
			if (!ApplyTimelineEdits(tl, frame, keyframe, edits))
				return MakeTextResult("Failed to edit light color.", true);
		}
		return MakeJsonResult(QJsonObject{{"save_id", tl->save_id.ToStr().QStr()}, {"frame", frame},
			{"kelvin", kelvin}, {"color", ColorToHex(color)}, {"changed", !unchanged}});
	}

	QJsonObject McpServer::ToolGetCameraFraming(const QJsonObject& args)
	{
		for (auto it = args.begin(); it != args.end(); ++it)
			if (it.key() != "camera_save_id" && it.key() != "target_save_ids" &&
				it.key() != "width" && it.key() != "height" && it.key() != "fit_fraction")
				return MakeTextResult("Unknown camera framing field.", true);
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["target_save_ids"].isArray() || args["target_save_ids"].toArray().isEmpty() ||
			args["target_save_ids"].toArray().size() > 32)
			return MakeTextResult("Specify a camera and 1 to 32 spatial targets.", true);
		if (global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish the active editor operation first.", true);

		const bool fitting = args.contains("fit_fraction");
		const double fraction = args["fit_fraction"].toDouble();
		if (fitting && (!args["fit_fraction"].isDouble() || !std::isfinite(fraction) || fraction < 0.1 || fraction > 1))
			return MakeTextResult("Fit fraction must be between 0.1 and 1.", true);
		auto* camera = FindCameraByArg(args);
		CameraLens::Reading lens;
		QString error;
		if (!CameraLens::Read(camera, CameraLens::DefaultSensorHeight, std::nullopt, lens, error))
			return MakeTextResult(error, true);
		if (args.contains("width") || args.contains("height"))
		{
			const double w = args["width"].toDouble(-1), h = args["height"].toDouble(-1);
			if (!args["width"].isDouble() || !args["height"].isDouble() ||
				!ValidKeyframeFrame(w) || !ValidKeyframeFrame(h) ||
				w < RenderMinSide || w > RenderMaxWidth || h < RenderMinSide || h > RenderMaxHeight)
				return MakeTextResult("Specify both export dimensions within native render limits.", true);
			lens.width = w;
			lens.height = h;
		}

		using Point = std::array<double, 3>;
		auto point = [](VecType v) -> Point { return {v.Real(X_), v.Real(Y_), v.Real(Z_)}; };
		auto sub = [](const Point& a, const Point& b) -> Point {
			return {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
		};
		auto cross = [](const Point& a, const Point& b) -> Point {
			return {a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]};
		};
		auto dot = [](const Point& a, const Point& b) {
			return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
		};
		auto normalize = [](Point& p) {
			const double length = std::hypot(p[0], p[1], p[2]);
			if (!std::isfinite(length) || length <= 1e-12)
				return false;
			for (double& x : p)
				x /= length;
			return true;
		};
		const Point origin = point(point3D_copy(camera->world_pos));
		const Point matrixOrigin = point(point3D_mul_matrix(point3D(IntType(0)), camera->matrix));
		Point forward = sub(point(point3D_mul_matrix(point3D(IntType(0), IntType(1), IntType(0)), camera->matrix)), origin);
		Point up = sub(point(point3D_mul_matrix(point3D(IntType(0), IntType(0), IntType(1)), camera->matrix)), matrixOrigin);
		if (!normalize(forward) || !normalize(up))
			return MakeTextResult("Degenerate native camera orientation.", true);
		Point right = cross(up, forward);
		if (!normalize(right))
			return MakeTextResult("Degenerate native camera orientation.", true);
		up = cross(forward, right);
		const double ty = std::tan(lens.verticalFov * std::acos(-1.0) / 360.0);
		const double tx = ty * lens.width / lens.height;
		const double nearDepth = clip_near;
		const double farDepth = global::_app->project_render_distance.ToReal();
		if (!(tx > 0) || !(ty > 0) || !std::isfinite(tx) || !std::isfinite(farDepth) || farDepth <= nearDepth)
			return MakeTextResult("Invalid camera projection or clip range.", true);

		QSet<QString> seen;
		QJsonArray targets, blockers;
		double extent = 0;
		for (const QJsonValue& entry : args["target_save_ids"].toArray())
		{
			const QString id = entry.toString();
			if (!entry.isString() || id.isEmpty() || id.size() > 256 || seen.contains(id))
				return MakeTextResult("Target save_ids must be distinct nonempty strings.", true);
			seen.insert(id);
			auto* target = FindTimelineByArg(QJsonObject{{"save_id", id}});
			if (!target || target == camera || !target->value_type.IntValue(e_value_type_TRANSFORM_POS) ||
				target->type == e_tl_type_MODIFIER || target->type == e_tl_type_AUDIO_TRACK || target->type == e_tl_type_CAMERA_EFFECT)
				return MakeTextResult("Choose existing spatial target pivots.", true);
			const Point delta = sub(point(point3D_copy(target->world_pos)), origin);
			const double depth = dot(delta, forward);
			if (!std::isfinite(depth))
				return MakeTextResult("Nonfinite target position.", true);
			QJsonValue uv(QJsonValue::Null);
			const char* status = "behind";
			bool safe90 = false, safe80 = false;
			if (depth > 0)
			{
				const double x = 0.5 + dot(delta, right) / (2 * depth * tx);
				const double y = 0.5 - dot(delta, up) / (2 * depth * ty);
				if (!std::isfinite(x) || !std::isfinite(y))
					return MakeTextResult("Nonfinite target projection.", true);
				uv = QJsonArray{x, y};
				if (depth < nearDepth)
					status = "near_clip";
				else if (depth > farDepth)
					status = "far_clip";
				else if (x < 0 || x > 1 || y < 0 || y > 1)
					status = "outside_frame";
				else
				{
					status = "in_frame";
					safe90 = x >= 0.05 && x <= 0.95 && y >= 0.05 && y <= 0.95;
					safe80 = x >= 0.1 && x <= 0.9 && y >= 0.1 && y <= 0.9;
				}
			}
			if (fitting)
			{
				if (depth < nearDepth || depth > farDepth)
					blockers.append(id);
				else
				{
					const auto coordinates = uv.toArray();
					extent = std::max(extent, std::max(std::abs(coordinates[0].toDouble()-0.5),
						std::abs(coordinates[1].toDouble()-0.5)));
				}
			}
			targets.append(QJsonObject{{"save_id", id}, {"optical_depth", depth}, {"uv", uv},
				{"status", status}, {"safe90", safe90}, {"safe80", safe80}});
		}
		QJsonObject result{{"camera_save_id", camera->save_id.ToStr().QStr()},
			{"frame", lens.frame}, {"width", lens.width}, {"height", lens.height}, {"vertical_fov", lens.verticalFov},
			{"near_clip", nearDepth}, {"far_clip", farDepth}, {"projection", "unshaken_perspective"}, {"targets", targets}};
		if (fitting)
		{
			QJsonObject fit{{"fraction", fraction}, {"current_fits", blockers.isEmpty() && extent <= fraction * 0.5},
				{"blocking_save_ids", blockers}, {"recommended_vertical_fov", QJsonValue(QJsonValue::Null)},
				{"focal_length_mm", QJsonValue(QJsonValue::Null)}, {"sensor_height_mm", CameraLens::DefaultSensorHeight}};
			QString status;
			if (!blockers.isEmpty())
				status = "clip_blocked";
			else if (extent == 0)
				status = "centered";
			else
			{
				const double required = 2 * std::atan2(extent * ty, fraction * 0.5) * 180 / CameraLens::Pi;
				fit["required_vertical_fov"] = required;
				const double recommended = std::max(1.0, std::ceil(required * 100000.0) / 100000.0);
				if (recommended > 170)
					status = "outside_native_fov";
				else
				{
					status = "fit";
					fit["recommended_vertical_fov"] = recommended;
					const auto focal = CameraLens::EquivalentFocal(recommended, CameraLens::DefaultSensorHeight);
					if (focal)
					{
						const auto roundtrip = CameraLens::VerticalFov(*focal, CameraLens::DefaultSensorHeight);
						if (roundtrip && *roundtrip == recommended)
							fit["focal_length_mm"] = *focal;
					}
					const double scale = ty / std::tan(recommended * CameraLens::Pi / 360.0);
					QJsonArray predicted;
					for (const auto& item : targets)
					{
						const auto row = item.toObject();
						const auto uv = row["uv"].toArray();
						predicted.append(QJsonObject{{"save_id", row["save_id"]},
							{"uv", QJsonArray{0.5 + (uv[0].toDouble()-0.5) * scale, 0.5 + (uv[1].toDouble()-0.5) * scale}}});
					}
					fit["targets"] = predicted;
				}
			}
			fit["status"] = status;
			result["fit"] = fit;
		}
		return MakeJsonResult(result);
	}

	QJsonObject McpServer::ToolGetVideoTemplates(const QJsonObject& args)
	{
		if (!args.isEmpty())
			return MakeTextResult("Video template listing takes no arguments.", true);
		QJsonArray presets;
		if (const auto* list = FindList(global::videotemplate_list))
			for (const auto& entry : list->vec)
				if (const auto* preset = ObjTypeOpt(obj_videotemplate, entry.value.ToInt()))
				{
					const double w = preset->width.ToReal(), h = preset->height.ToReal();
					if (w <= 0 || h <= 0)
						continue;
					presets.append(QJsonObject{{"id", preset->name.ToStr().QStr()}, {"width", w}, {"height", h},
						{"aspect", w / h}, {"mcp_export_dimensions_supported", w >= RenderMinSide &&
						w <= RenderMaxWidth && h >= RenderMinSide && h <= RenderMaxHeight}});
				}
		return MakeJsonResult(QJsonObject{{"presets", presets}});
	}

	QJsonObject McpServer::ToolSetVideoTemplate(const QJsonObject& args)
	{
		const bool cameraEdit = args.contains("camera_save_id");
		if (args.size() != (cameraEdit ? 3 : 1) || !args["preset"].isString() ||
			(cameraEdit && (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()))))
			return MakeTextResult("Specify a native template and optionally a camera save_id and existing integer frame.", true);
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Finish the active editor operation first.", true);
		const QString name = args["preset"].toString();
		const bool useProject = name == "use_project";
		obj_videotemplate* preset = nullptr;
		if (!useProject)
			if (const auto* list = FindList(global::videotemplate_list))
				for (const auto& entry : list->vec)
					if (auto* candidate = ObjTypeOpt(obj_videotemplate, entry.value.ToInt());
						candidate && candidate->name.ToStr().QStr() == name)
					{
						preset = candidate;
						break;
					}
		if ((!preset && !useProject) || (useProject && !cameraEdit))
			return MakeTextResult("Unknown video template.", true);
		const double w = useProject ? global::_app->project_video_width.ToReal() : preset->width.ToReal();
		const double h = useProject ? global::_app->project_video_height.ToReal() : preset->height.ToReal();
		if (!(w > 0 && h > 0) || !std::isfinite(w) || !std::isfinite(h) ||
			(!useProject && (w > surface_get_max_size() || h > surface_get_max_size())))
			return MakeTextResult("Video template exceeds native surface limits.", true);
		ScopeAny app(global::_app->id);
		bool changed = false;
		QJsonObject result{{"preset", name}, {"width", w}, {"height", h}, {"use_project", useProject}};
		if (!cameraEdit)
		{
			changed = global::_app->project_video_width.ToReal() != w || global::_app->project_video_height.ToReal() != h;
			if (changed)
				action_project_video_template(app, preset->id);
		}
		else
		{
			auto* camera = FindCameraByArg(args);
			const double frame = args["frame"].toDouble();
			auto* key = camera ? FindKeyframe(camera, frame) : nullptr;
			if (!camera || !camera->animated || camera->lock || !key)
				return MakeTextResult("Choose an existing unlocked animated camera keyframe.", true);
			const IntType index = ds_list_find_index(camera->keyframe_list, key->id);
			if (index < 0)
				return MakeTextResult("Camera keyframe not in native list.", true);
			const IntType channels[]{e_value_CAM_SIZE_USE_PROJECT, e_value_CAM_WIDTH, e_value_CAM_HEIGHT};
			const VarType values[]{BoolType(useProject), RealType(w), RealType(h)};
			ArrType vids, previous, next;
			for (int n = 0; n < (useProject ? 1 : 3); ++n)
			{
				if (tl_value_clamp_constraint(ScopeAny(camera->id), channels[n],
					tl_value_clamp(channels[n], values[n])) != values[n])
					return MakeTextResult("Template is outside native camera limits.", true);
				if (key->value.Value(channels[n]) != values[n])
				{
					vids.Append(channels[n]);
					previous.Append(key->value.Value(channels[n]));
					next.Append(values[n]);
				}
			}
			changed = vids.Size() > 0;
			if (changed)
			{
				QScopedValueRollback<BoolType> separate(global::history_separate, true);
				const IntType historyId = history_set(app, ID_tl_value_set);
				auto* history = static_cast<obj_history*>(Obj(historyId));
				history->par_script = ID_tl_value_set;
				history->tl_set_amount = 0;
				history->kf_add_amount = 0;
				history->kf_set_amount = 1;
				history->value = vids;
				history->par_set_amount = vids.Size();
				history->par_set_n = vids.Size();
				history->kf_set_tl_save_id.Append(save_id_get(camera->id));
				history->kf_set_index.Append(index);
				history->kf_set_created.Append(false);
				history->kf_set_old_value.Append(previous);
				history->kf_set_new_value.Append(next);
				global::history_data = historyId;
				{
					QScopedValueRollback<BoolType> redo(global::history_redo, true);
					tl_value_set(app);
				}
			}
			result["camera_save_id"] = camera->save_id.ToStr().QStr();
			result["frame"] = frame;
		}
		if (changed)
		{
			global::_app->project_changed = true;
			render_world_changed();
			view_changed();
		}
		result["changed"] = changed;
		return MakeJsonResult(result);
	}

	QJsonObject McpServer::ToolConfigureCameraDof(const QJsonObject& args)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()))
			return MakeTextResult("Specify camera_save_id and an existing depth-of-field effect keyframe.", true);
		QJsonObject edits = args;
		edits.remove("camera_save_id");
		edits.remove("frame");
		QJsonObject result;
		QString error;
		return CameraLens::ConfigureDof(FindCameraByArg(args), args["frame"].toDouble(), edits, result, error)
			? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolConfigureCameraBloom(const QJsonObject& args)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()))
			return MakeTextResult("Specify camera_save_id and an existing bloom effect keyframe.", true);
		QJsonObject edits = args;
		edits.remove("camera_save_id");
		edits.remove("frame");
		QJsonObject result;
		QString error;
		return CameraLens::ConfigureBloom(FindCameraByArg(args), args["frame"].toDouble(), edits, result, error)
			? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolConfigureCameraGrade(const QJsonObject& args)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()))
			return MakeTextResult("Specify camera_save_id and an existing color-correction effect keyframe.", true);
		QJsonObject edits = args;
		edits.remove("camera_save_id");
		edits.remove("frame");
		QJsonObject result;
		QString error;
		return CameraLens::ConfigureGrade(FindCameraByArg(args), args["frame"].toDouble(), edits, result, error)
			? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolCameraExposure(const QJsonObject& args, bool apply)
	{
		auto valid = [](const QJsonObject& item) {
			return item["camera_save_id"].isString() && !item["camera_save_id"].toString().isEmpty() &&
				item["camera_save_id"].toString().size() <= 256 && item["frame"].isDouble() &&
				ValidKeyframeFrame(item["frame"].toDouble());
		};
		QJsonObject result;
		QString error;
		if (!apply)
		{
			if (args.size() != 2 || !valid(args))
				return MakeTextResult("Specify camera_save_id and an existing integer effect keyframe.", true);
			return CameraLens::ReadExposure(FindCameraByArg(args), args["frame"].toDouble(), result, error)
				? MakeJsonResult(result) : MakeTextResult(error, true);
		}
		if (args.size() != 1 || !args["targets"].isArray() || args["targets"].toArray().isEmpty() ||
			args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 existing camera exposure keyframes.", true);
		QVector<CameraLens::ExposureTarget> targets;
		for (const auto& value : args["targets"].toArray())
		{
			const auto item = value.toObject();
			if (item.size() != 3 || !valid(item) || !item["stops"].isDouble())
				return MakeTextResult("Each exposure target needs camera_save_id, frame and numeric stops.", true);
			targets.push_back({FindCameraByArg(item), item["frame"].toDouble(), item["stops"].toDouble()});
		}
		return CameraLens::ApplyExposures(targets, result, error) ? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolGetCameraLens(const QJsonObject& args)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty())
			return MakeTextResult("camera_save_id is required.", true);
		if (args.contains("sensor_height_mm") && !args["sensor_height_mm"].isDouble())
			return MakeTextResult("sensor_height_mm must be a number.", true);
		std::optional<double> frame;
		if (args.contains("frame"))
		{
			if (!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()))
				return MakeTextResult("frame must be a nonnegative integer.", true);
			frame = args["frame"].toDouble();
		}
		auto* camera = FindCameraByArg(args);
		const double sensor = args["sensor_height_mm"].toDouble(CameraLens::DefaultSensorHeight);
		CameraLens::Reading reading;
		QString error;
		if (!CameraLens::Read(camera, sensor, frame, reading, error))
			return MakeTextResult(error, true);
		QJsonObject out = CameraLens::Json(reading);
		out["camera_save_id"] = camera->save_id.ToStr().QStr();
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolCameraCutSheet(const QJsonObject& args)
	{
		for (auto it = args.begin(); it != args.end(); ++it)
			if (it.key() != "offset" && it.key() != "limit")
				return MakeTextResult("Unknown cut sheet field.", true);
		const auto offset = args.value("offset").isUndefined() ? QJsonValue(0) : args.value("offset");
		const auto limit = args.value("limit").isUndefined() ? QJsonValue(32) : args.value("limit");
		const double o = offset.toDouble(-1), l = limit.toDouble(-1);
		if (!offset.isDouble() || !ValidKeyframeFrame(o) || o > 32768 ||
			!limit.isDouble() || !ValidKeyframeFrame(l) || l < 1 || l > 32)
			return MakeTextResult("offset must be an integer from 0 to 32768 and limit from 1 to 32.", true);
		QJsonObject result;
		QString error;
		return CameraLens::ReadCutSheet(int(o), int(l), result, error) ? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolCameraCut(const QJsonObject& args, bool apply)
	{
		if (!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()) ||
			args.size() != (apply ? 2 : 1) ||
			(apply && (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty())))
			return MakeTextResult("Specify an aligned integer frame and, for editing, camera_save_id.", true);
		QJsonObject result;
		QString error;
		const double frame = args["frame"].toDouble();
		const bool ok = apply ? CameraLens::ApplyCut(FindCameraByArg(args), frame, result, error) :
			CameraLens::ReadCut(frame, result, error);
		return ok ? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolSetCameraLensKeys(const QJsonObject& args)
	{
		if (args.size() != 1 || !args["targets"].isArray() || args["targets"].toArray().isEmpty() ||
			args["targets"].toArray().size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 existing camera lens keyframes.", true);
		QVector<CameraLens::LensTarget> targets;
		for (const auto& value : args["targets"].toArray())
		{
			const QJsonObject item = value.toObject();
			if (!value.isObject() || !item["camera_save_id"].isString() || item["camera_save_id"].toString().isEmpty() ||
				item["camera_save_id"].toString().size() > 256 || !item["frame"].isDouble() ||
				!ValidKeyframeFrame(item["frame"].toDouble()) || !item["focal_length_mm"].isDouble() ||
				(item.contains("sensor_height_mm") && !item["sensor_height_mm"].isDouble()))
				return MakeTextResult("Each target requires a camera save_id, existing integer frame and numeric focal length.", true);
			for (auto it = item.constBegin(); it != item.constEnd(); ++it)
				if (it.key() != "camera_save_id" && it.key() != "frame" && it.key() != "focal_length_mm" && it.key() != "sensor_height_mm")
					return MakeTextResult("Unknown camera lens keyframe field.", true);
			targets.push_back({FindCameraByArg(item), item["frame"].toDouble(), item["focal_length_mm"].toDouble(),
				item["sensor_height_mm"].toDouble(CameraLens::DefaultSensorHeight)});
		}
		QJsonObject result;
		QString error;
		return CameraLens::ApplyLenses(targets, result, error) ? MakeJsonResult(result) : MakeTextResult(error, true);
	}

	QJsonObject McpServer::ToolSetCameraLens(const QJsonObject& args)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["frame"].isDouble() || !ValidKeyframeFrame(args["frame"].toDouble()) ||
			!args["focal_length_mm"].isDouble() ||
			(args.contains("sensor_height_mm") && !args["sensor_height_mm"].isDouble()))
			return MakeTextResult("Specify camera_save_id, an existing integer keyframe, and numeric focal length.", true);
		auto* camera = FindCameraByArg(args);
		const double frame = args["frame"].toDouble();
		const double focal = args["focal_length_mm"].toDouble();
		const double sensor = args["sensor_height_mm"].toDouble(CameraLens::DefaultSensorHeight);
		CameraLens::Reading reading;
		QString error;
		bool changed = false;
		if (!CameraLens::Apply(camera, frame, focal, sensor, reading, changed, error))
			return MakeTextResult(error, true);
		QJsonObject out = CameraLens::Json(reading);
		out["camera_save_id"] = camera->save_id.ToStr().QStr();
		out["requested_focal_length_mm"] = focal;
		out["changed"] = changed;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolCameraFocusTarget(const QJsonObject& args, bool apply)
	{
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			!args["target_save_id"].isString() || args["target_save_id"].toString().isEmpty())
			return MakeTextResult("Specify camera_save_id and target_save_id.", true);
		auto* camera = FindCameraByArg(args);
		const VarType found = save_id_find(StringType(args["target_save_id"].toString()));
		auto* target = found != null_ ? ObjTypeOpt(obj_timeline, found.ToInt()) : nullptr;
		CameraLens::FocusReading reading;
		QString error;
		bool changed = false;
		const bool ok = apply ? CameraLens::ApplyFocus(camera, target, reading, changed, error) :
			CameraLens::ReadFocus(camera, target, reading, error);
		if (!ok)
			return MakeTextResult(error, true);
		QJsonObject out = CameraLens::Json(reading);
		out["camera_save_id"] = camera->save_id.ToStr().QStr();
		out["target_save_id"] = target->save_id.ToStr().QStr();
		out["changed"] = changed;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolCameraLookAt(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* cam = FindCameraByArg(args);
		if (!cam)
			return MakeTextResult("Camera timeline not found.", true);
		if (cam->parent != global::_app->id)
			return MakeTextResult("camera_look_at currently requires an unparented camera.", true);
		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		auto validPoint = [](const QJsonValue& value) {
			if (!IsNumericPoint(value, 3))
				return false;
			for (const QJsonValue& component : value.toArray())
				if (!std::isfinite(component.toDouble()))
					return false;
			return true;
		};
		if (args.contains("pos") && !validPoint(args["pos"]))
			return MakeTextResult("pos must contain three numbers.", true);
		if (args.contains("target") && !validPoint(args["target"]))
			return MakeTextResult("target must contain three numbers.", true);
		if (args.contains("target_offset") && !validPoint(args["target_offset"]))
			return MakeTextResult("target_offset must contain three numbers.", true);
		obj_timeline* targetTimeline = nullptr;
		if (!args.contains("target"))
		{
			if (args["target_save_id"].isString())
			{
				VarType found = save_id_find(StringType(args["target_save_id"].toString()));
				if (found != null_)
					targetTimeline = ObjTypeOpt(obj_timeline, found.ToInt());
			}
			if (!targetTimeline)
				return MakeTextResult("Provide target [x,y,z] or valid target_save_id.", true);
		}
		if (args.contains("frame"))
		{
			action_tl_play_break(ScopeAny(global::_app->id));
			global::_app->timeline_marker = frame;
			app_update_animate(ScopeAny(global::_app->id));
		}


		double cx = cam->value.Value(e_value_POS_X).ToReal();
		double cy = cam->value.Value(e_value_POS_Y).ToReal();
		double cz = cam->value.Value(e_value_POS_Z).ToReal();
		QJsonObject vals;
		if (args.contains("pos") && args["pos"].isArray() && args["pos"].toArray().size() >= 3)
		{
			QJsonArray p = args["pos"].toArray();
			cx = p[0].toDouble();
			cy = p[1].toDouble();
			cz = p[2].toDouble();
			vals["pos_x"] = cx;
			vals["pos_y"] = cy;
			vals["pos_z"] = cz;
		}

		double tx = 0.0, ty = 0.0, tz = 0.0;
		if (args.contains("target"))
		{
			QJsonArray t = args["target"].toArray();
			tx = t[0].toDouble();
			ty = t[1].toDouble();
			tz = t[2].toDouble();
		}
		else
		{
			tl_update_matrix(ScopeAny(targetTimeline->id));
			tx = targetTimeline->world_pos.Value(X_).ToReal();
			ty = targetTimeline->world_pos.Value(Y_).ToReal();
			tz = targetTimeline->world_pos.Value(Z_).ToReal();
		}

		if (args.contains("target_offset") && args["target_offset"].isArray() && args["target_offset"].toArray().size() >= 3)
		{
			QJsonArray off = args["target_offset"].toArray();
			tx += off[0].toDouble();
			ty += off[1].toDouble();
			tz += off[2].toDouble();
		}

		double rx = 0.0, rz = 0.0;
		ComputeLookAtAngles(cx, cy, cz, tx, ty, tz, rx, rz);
		vals["rot_x"] = rx;
		vals["rot_y"] = 0.0;
		vals["rot_z"] = rz;
		if (args.contains("transition") && args["transition"].isString())
			vals["transition"] = args["transition"].toString();

		QJsonObject callArgs;
		callArgs["save_id"] = cam->save_id.ToStr().QStr();
		callArgs["values"] = vals;
		if (args.contains("frame") && args["frame"].isDouble())
		{
			callArgs["frame"] = args["frame"].toDouble();
			QJsonObject result = ToolAddKeyframe(callArgs);
			if (result["isError"].toBool())
				return result;
		}
		else
		{
			QJsonObject result = ToolSetTimelineValues(callArgs);
			if (result["isError"].toBool())
				return result;
		}

		QJsonObject out;
		out["save_id"] = cam->save_id.ToStr().QStr();
		out["pos"] = QJsonArray{cx, cy, cz};
		out["target"] = QJsonArray{tx, ty, tz};
		out["rot_x"] = rx;
		out["rot_z"] = rz;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolAddKeyframe(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		RealType frame;
		if (!ReadFrame(args, frame, true))
			return MakeTextResult("frame must be a nonnegative integer.", true);

		if (args.contains("values") && !args["values"].isObject())
			return MakeTextResult("values must be an object.", true);

		QJsonObject valueResult;
		if (!args["values"].toObject().isEmpty() || args.contains("look_at") || args.contains("text") || args.contains("ease_in") || args.contains("ease_out"))
		{
			QJsonObject result = ToolSetTimelineValues(args);
			if (result["isError"].toBool())
				return result;
			valueResult = QJsonDocument::fromJson(result["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object();
		}
		else if (!ApplyTimelineEdits(tl, frame, true, {}))
			return MakeTextResult("Failed to create keyframe.", true);
		obj_keyframe* kf = FindKeyframe(tl, frame);
		if (!kf)
			return MakeTextResult("Failed to create keyframe.", true);
		valueResult["keyframe_id"] = qint64(kf->id);
		valueResult["frame"] = frame;
		valueResult["save_id"] = tl->save_id.ToStr().QStr();
		return MakeJsonResult(valueResult);
	}

	QJsonObject McpServer::ToolSetKeyframes(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		if (args.contains("include_values") && !args["include_values"].isBool())
			return MakeTextResult("include_values must be a boolean.", true);
		const bool includeValues = args["include_values"].toBool();

		QVector<KeyframeInput> frames;
		QString error = ReadKeyframeBatch(args["keyframes"], frames);
		if (!error.isEmpty())
			return MakeTextResult(error, true);

		QVector<QList<QPair<IntType, VarType>>> edits;
		edits.reserve(frames.size());
		QHash<QString, IntType> propertyIds;
		const bool reusePropertyIds = frames.size() > 1;
		for (int i = 0; i < frames.size(); i++)
		{
			QList<QPair<IntType, VarType>> frameEdits;
			QSet<IntType> properties;
			const QJsonObject& values = frames[i].values;
			for (auto it = values.begin(); it != values.end(); ++it)
			{
				IntType vid;
				if (reusePropertyIds)
				{
					const auto found = propertyIds.constFind(it.key());
					if (found != propertyIds.constEnd())
						vid = found.value();
					else
					{
						vid = FindListIndexCI(global::value_name_list, it.key());
						propertyIds.insert(it.key(), vid);
					}
				}
				else
					vid = FindListIndexCI(global::value_name_list, it.key());
				if (vid < 0)
					return MakeTextResult(QString("keyframes[%1]: unknown value: %2").arg(i).arg(it.key()), true);
				if (properties.contains(vid))
					return MakeTextResult(QString("keyframes[%1]: duplicate value: %2").arg(i).arg(it.key()), true);
				properties.insert(vid);
				VarType value;
				if (!JsonToGmlVar(vid, it.value(), value))
					return MakeTextResult(QString("keyframes[%1]: invalid value for %2").arg(i).arg(it.key()), true);
				frameEdits.append(qMakePair(vid, value));
			}
			edits.append(frameEdits);
		}

		QJsonObject out;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["undo_grouped"] = false;
		QJsonArray results;
		for (int i = 0; i < frames.size(); i++)
		{
			const bool created = includeValues && !FindKeyframe(tl, frames[i].frame);
			obj_keyframe* kf = ApplyTimelineEdits(tl, frames[i].frame, true, edits[i]) ?
				FindKeyframe(tl, frames[i].frame) : nullptr;
			if (!kf)
			{
				out["completed"] = results.size();
				out["keyframes"] = results;
				out["failed_frame"] = frames[i].frame;
				out["error"] = "Failed to create or edit keyframe.";
				return MakeJsonResult(out, true);
			}
			QJsonObject result{{"frame", frames[i].frame}, {"keyframe_id", qint64(kf->id)}};
			if (includeValues)
			{
				result["created"] = created;
				result["values"] = SerializeValues(kf->value, tl->value_default);
			}
			results.append(result);
		}
		out["completed"] = results.size();
		out["keyframes"] = results;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetKeyframeCurve(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		RealType frame;
		if (!ReadFrame(args, frame, true))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		obj_keyframe* kf = FindKeyframe(tl, frame);
		if (!kf || !tl->animated)
			return MakeTextResult("An existing animated keyframe is required.", true);

		const bool handles = args.contains("ease_in") || args.contains("ease_out");
		if (!handles && !args.contains("transition"))
			return MakeTextResult("Provide transition or a control point.", true);
		QString transition;
		if (args.contains("transition"))
		{
			if (!args["transition"].isString())
				return MakeTextResult("transition must be a string.", true);
			IntType index = FindListIndexCI(global::transition_list, args["transition"].toString());
			if (index < 0)
				return MakeTextResult("Unknown native transition.", true);
			transition = DsList(global::transition_list).Value(index).ToStr().QStr();
			if (handles && transition != "bezier")
				return MakeTextResult("Control points require the bezier transition.", true);
		}
		else
			transition = "bezier";

		QList<QPair<IntType, VarType>> edits;
		auto appendChanged = [&](IntType id, const VarType& value) {
			if (kf->value.Value(id) != value)
				edits.append(qMakePair(id, value));
		};
		appendChanged(e_value_TRANSITION, StringType(transition));
		auto appendPoint = [&](const QString& key, IntType xid, IntType yid) {
			if (!args.contains(key))
				return true;
			if (!IsNumericPoint(args[key], 2))
				return false;
			const QJsonArray point = args[key].toArray();
			const double x = point[0].toDouble(), y = point[1].toDouble();
			if (!std::isfinite(x) || !std::isfinite(y) || x < 0.0 || x > 1.0)
				return false;
			appendChanged(xid, RealType(x));
			appendChanged(yid, RealType(y));
			return true;
		};
		if (!appendPoint("ease_in", e_value_EASE_IN_X, e_value_EASE_IN_Y) ||
			!appendPoint("ease_out", e_value_EASE_OUT_X, e_value_EASE_OUT_Y))
			return MakeTextResult("Control points require finite [x,y] with x from 0 to 1.", true);

		const bool changed = !edits.isEmpty();
		if (changed)
		{
			if (!ApplyTimelineEdits(tl, frame, true, edits))
				return MakeTextResult("Failed to edit keyframe.", true);
			kf = FindKeyframe(tl, frame);
			if (!kf)
				return MakeTextResult("Failed to resolve edited keyframe.", true);
		}
		QJsonObject out = SerializeKeyframeCurve(kf);
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["frame"] = frame;
		out["changed"] = changed;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetKeyframeChannelCurve(const QJsonObject& args)
	{
		if (global::_app->timeline_playing || global::frame_inline_target != null_)
			return MakeTextResult("Pause playback and finish the active inline edit first.", true);
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "frame" && it.key() != "channel" &&
				it.key() != "ease_in" && it.key() != "ease_out" && it.key() != "clear")
				return MakeTextResult("Unknown channel curve argument.", true);
		if (!args["save_id"].isString() || args["save_id"].toString().isEmpty() || !args["channel"].isString())
			return MakeTextResult("Provide save_id and a supported channel.", true);
		const int channel = ChannelCurves::Index(args["channel"].toString());
		RealType frame;
		if (channel < 0 || !ReadFrame(args, frame, true))
			return MakeTextResult("Invalid channel or existing frame.", true);
		const bool clear = args["clear"].toBool(false);
		if (args.contains("clear") && !args["clear"].isBool())
			return MakeTextResult("clear must be a boolean.", true);
		ChannelCurves::Bezier controls{};
		if (clear ? (args.contains("ease_in") || args.contains("ease_out")) :
			!ChannelCurves::ReadBezier(args["ease_in"], args["ease_out"], controls))
			return MakeTextResult("Provide both valid Bezier controls or clear=true.", true);

		obj_timeline* tl = FindTimelineByArg(args);
		const IntType types[]{e_value_type_TRANSFORM_POS, e_value_type_TRANSFORM_ROT, e_value_type_TRANSFORM_SCA};
		if (!tl || !tl->animated || tl->lock || tl->hide || tl->parent != global::_app->id ||
			!idArr(tl->id, value_type).IntValue(types[channel / 3]))
			return MakeTextResult("Target requires an unlocked animated root timeline with the requested channel.", true);
		if (List* children = FindList(tl->tree_list))
			if (children->vec.size() != 0)
				return MakeTextResult("Target timeline must have no children.", true);
		obj_keyframe* kf = FindKeyframe(tl, frame);
		if (!kf)
			return MakeTextResult("Existing keyframe required.", true);
		if (!clear && ds_list_find_index(tl->keyframe_list, kf->id) >= ds_list_size(tl->keyframe_list) - 1)
			return MakeTextResult("An outgoing keyframe segment is required.", true);

		const VarType stored = kf->value.Value(e_value_CHANNEL_CURVES);
		ChannelCurves::Set set{};
		if (!stored.IsString() || !ChannelCurves::Decode(stored.ToStr().QStr(), set))
			return MakeTextResult("Invalid stored independent curves.", true);
		if (clear)
			set[channel].reset();
		else
			set[channel] = controls;
		const StringType encoded(ChannelCurves::Encode(set));
		const bool changed = stored != encoded;
		if (changed)
		{
			PrepareTimelineEdit(tl, frame);
			kf = FindKeyframe(tl, frame);
			if (!CommitChannelCurveValue(tl, kf, encoded))
				return MakeTextResult("Failed to edit independent keyframe curve.", true);
		}
		const QJsonObject data = ChannelCurves::EncodeObject(set);
		return MakeJsonResult(QJsonObject{{"save_id", tl->save_id.ToStr().QStr()}, {"frame", frame},
			{"channel", args["channel"]}, {"changed", changed},
			{"curve", data.contains(args["channel"].toString()) ? data.value(args["channel"].toString()) : QJsonValue(QJsonValue::Null)}});
	}

	QJsonObject McpServer::ToolSetKeyframePositions(const QJsonObject& args)
	{
		return ToolEditExistingTransformKeys(args, true);
	}

	QJsonObject McpServer::ToolSetKeyframeTransforms(const QJsonObject& args)
	{
		return ToolEditExistingTransformKeys(args, false);
	}

	QJsonObject McpServer::ToolEditExistingTransformKeys(const QJsonObject& args, bool positionsOnly)
	{
		if (!ClipEditorIdle())
			return MakeTextResult(positionsOnly ? "Pause playback and finish the active inline edit first." :
				"Pause playback and finish the current editor operation first.", true);
		if (positionsOnly && !args["targets"].isArray())
			return MakeTextResult("targets must be an array.", true);
		const QJsonArray inputs = args["targets"].toArray();
		if ((!positionsOnly && args.size() != 1) || !args["targets"].isArray() ||
			inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult(positionsOnly ? "Invalid number of targets." :
				"Provide 1 to 256 existing transform keyframes.", true);

		const char* names[]{"position", "rotation", "scale"};
		const IntType channels[]{e_value_POS_X, e_value_ROT_X, e_value_SCA_X};
		const IntType types[]{e_value_type_TRANSFORM_POS, e_value_type_TRANSFORM_ROT, e_value_type_TRANSFORM_SCA};
		struct Target
		{
			obj_timeline* timeline;
			obj_keyframe* keyframe;
			IntType index;
			std::array<VarType, 9> oldValues, newValues;
			std::array<bool, 3> groups{};
			bool changed = false;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		std::array<bool, 9> changedChannels{};
		for (const QJsonValue& input : inputs)
		{
			const QJsonObject item = input.toObject();
			if (positionsOnly && !input.isObject())
				return MakeTextResult("Each target must be an object.", true);
			if (positionsOnly && (item.size() != 3 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty()))
				return MakeTextResult("Each target requires save_id, frame and position.", true);
			if (!input.isObject() || !item["save_id"].isString() || item["save_id"].toString().isEmpty())
				return MakeTextResult("Each target requires a timeline save_id, frame and transform group.", true);
			for (auto it = item.constBegin(); it != item.constEnd(); ++it)
				if (it.key() != "save_id" && it.key() != "frame" && it.key() != "position" &&
					it.key() != "rotation" && it.key() != "scale")
					return MakeTextResult("Unknown transform target property: " + it.key(), true);
			RealType frame;
			if (!ReadFrame(item, frame, true) || (positionsOnly && !IsNumericPoint(item["position"], 3)))
				return MakeTextResult(positionsOnly ? "Invalid target frame or position." :
					"Invalid existing keyframe position.", true);
			obj_timeline* tl = FindTimelineByArg(item);
			if (positionsOnly)
			{
				if (!tl || !tl->animated || tl->lock || tl->parent != global::_app->id ||
					!tl->value_type.IntValue(e_value_type_TRANSFORM_POS))
					return MakeTextResult("Target requires an unlocked, animated root timeline with position channels.", true);
				if (List* children = FindList(tl->tree_list))
					if (!children->vec.isEmpty())
						return MakeTextResult("Target timeline must have no children.", true);
			}
			if (!tl || !tl->animated || tl->lock || tl->type == e_tl_type_MODIFIER)
				return MakeTextResult("Target requires an unlocked animated transform timeline.", true);
			obj_keyframe* key = FindKeyframe(tl, frame);
			if (!key || seen.contains(key->id))
				return MakeTextResult("Target keyframe is missing or duplicated.", true);
			const IntType index = ds_list_find_index(tl->keyframe_list, key->id);
			if (index < 0)
				return MakeTextResult("Target keyframe is not in the native timeline list.", true);
			seen.insert(key->id);
			Target target{tl, key, index, {}, {}, {}, false};
			int groupCount = 0;
			for (int group = 0; group < 3; ++group)
			{
				const QJsonValue requested = item[names[group]];
				const bool edit = item.contains(names[group]);
				target.groups[group] = edit;
				groupCount += edit;
				if (edit && (!tl->value_type.IntValue(types[group]) || !IsNumericPoint(requested, 3)))
					return MakeTextResult(QString("Unsupported or invalid local ") + names[group] + " group.", true);
				const QJsonArray values = requested.toArray();
				for (int axis = 0; axis < 3; ++axis)
				{
					const IntType vid = channels[group] + axis;
					const int n = group * 3 + axis;
					target.oldValues[n] = key->value.Value(vid);
					target.newValues[n] = target.oldValues[n];
					if (!edit)
						continue;
					const RealType value = values[axis].toDouble();
					if (!std::isfinite(value))
						return MakeTextResult(positionsOnly ? QString("Position components must be finite.") :
							QString("Local ") + names[group] + " is outside native value limits.", true);
					if (tl_value_clamp_constraint(ScopeAny(tl->id), vid,
						tl_value_clamp(vid, value)).ToReal() != value)
						return MakeTextResult(positionsOnly ? QString("Position is outside the timeline's native value limits.") :
							QString("Local ") + names[group] + " is outside native value limits.", true);
					if (target.oldValues[n].ToReal() != value)
					{
						target.newValues[n] = value;
						target.changed = true;
						changedChannels[n] = true;
					}
				}
			}
			if (!groupCount)
				return MakeTextResult("Each target must include position, rotation or scale.", true);
			targets.push_back(std::move(target));
		}

		int changed = 0;
		for (const Target& target : targets)
			changed += target.changed;
		if (changed)
		{
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_tl_value_set);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->par_script = ID_tl_value_set;
			history->tl_set_amount = 0;
			history->kf_add_amount = 0;
			history->kf_set_amount = changed;
			ArrType vids;
			for (int n = 0; n < 9; ++n)
				if (changedChannels[n])
					vids.Append(channels[n / 3] + n % 3);
			history->value = vids;
			history->par_set_amount = vids.Size();
			history->par_set_n = vids.Size();
			for (const Target& target : targets)
			{
				if (!target.changed)
					continue;
				history->kf_set_tl_save_id.Append(save_id_get(target.timeline->id));
				history->kf_set_index.Append(target.index);
				history->kf_set_created.Append(false);
				ArrType previous, next;
				for (int n = 0; n < 9; ++n)
					if (changedChannels[n])
					{
						previous.Append(target.oldValues[n]);
						next.Append(target.newValues[n]);
					}
				history->kf_set_old_value.Append(previous);
				history->kf_set_new_value.Append(next);
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			view_changed();
		}

		QJsonArray results;
		for (const Target& target : targets)
		{
			QJsonObject entry{{"save_id", target.timeline->save_id.ToStr().QStr()},
				{"frame", target.keyframe->position.ToReal()}, {"changed", target.changed}};
			for (int group = 0; group < 3; ++group)
			{
				if (!target.groups[group])
					continue;
				QJsonArray values;
				for (int axis = 0; axis < 3; ++axis)
					values.append(target.keyframe->value.Value(channels[group] + axis).ToReal());
				entry[names[group]] = values;
			}
			results.append(entry);
		}
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}

	QJsonObject McpServer::ToolSaveAnimationClip(const QJsonObject& args)
	{
		if (!ClipEditorIdle())
			return MakeTextResult("Finish the current editor operation first.", true);
		obj_timeline* tl = args["save_id"].isString() ? FindTimelineByArg(args) : nullptr;
		if (!ClipTimelineSupported(tl))
			return MakeTextResult("Choose a timeline with position, rotation and scale channels.", true);
		const double start = args["start_frame"].toDouble(-1), end = args["end_frame"].toDouble(-1);
		if (!ValidKeyframeFrame(start) || !ValidKeyframeFrame(end) || start > end)
			return MakeTextResult("Invalid clip frame range.", true);
		const double tempo = global::_app->project_tempo.ToReal();
		if (!std::isfinite(tempo) || tempo <= 0)
			return MakeTextResult("Invalid project tempo.", true);
		const QFileInfo info(args["output_path"].toString());
		if (!info.isAbsolute() || info.suffix().compare("miframes", Qt::CaseInsensitive) != 0 ||
			info.exists() || !info.absoluteDir().exists())
			return MakeTextResult("Choose a new absolute .miframes path in an existing directory.", true);

		QMap<double, QJsonObject> frames;
		if (List* list = FindList(tl->keyframe_list))
		{
			for (const auto& entry : list->vec)
			{
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
				if (!key)
					continue;
				const double frame = key->position.ToReal();
				if (frame < start || frame > end)
					continue;
				if (key->value.Value(e_value_CHANNEL_CURVES) != STR(0))
					return MakeTextResult("Animation clip export cannot preserve independent curves yet.", true);
				if (!ValidKeyframeFrame(frame) || frames.contains(frame) || frames.size() >= MaxKeyframeBatch)
					return MakeTextResult("Clip contains unsupported or too many keyframes.", true);
				QJsonObject values;
				for (IntType channel : ClipChannels)
				{
					const VarType value = key->value.Value(channel);
					const QJsonValue json = channel == e_value_TRANSITION ? QJsonValue(value.ToStr().QStr()) : QJsonValue(value.ToReal());
					VarType checked;
					if (!ClipChannelValue(channel, json, checked))
						return MakeTextResult("Clip contains unsupported transform or easing values.", true);
					values[ClipChannelName(channel)] = json;
				}
				frames.insert(frame, values);
			}
		}
		if (frames.isEmpty())
			return MakeTextResult("No keyframes in clip range.", true);
		const double first = frames.firstKey();
		QJsonArray keys;
		for (auto it = frames.constBegin(); it != frames.constEnd(); ++it)
			keys.append(QJsonObject{{"position", it.key() - first}, {"values", it.value()}});
		const QJsonObject document{
			{"format", int(project_format)}, {"is_model", false}, {"tempo", tempo},
			{"length", frames.lastKey() - first}, {"keyframes", keys},
			{"minions_clip", 1}, {"timeline_type", int(tl->type.ToInt())}
		};
		QTemporaryFile staged(info.absoluteDir().filePath(".clip-XXXXXX"));
		const QByteArray bytes = QJsonDocument(document).toJson(QJsonDocument::Compact);
		if (!staged.open() || staged.write(bytes) != bytes.size() || !staged.flush())
			return MakeTextResult("Could not write clip.", true);
		if (!staged.rename(info.absoluteFilePath()))
			return MakeTextResult("Could not publish clip without replacing an existing file.", true);
		staged.setAutoRemove(false);
		return MakeJsonResult(QJsonObject{{"path", info.absoluteFilePath()}, {"keyframes", keys.size()},
			{"length", frames.lastKey() - first}, {"tempo", tempo}});
	}

	QJsonObject McpServer::ToolApplyAnimationClip(const QJsonObject& args)
	{
		if (!ClipEditorIdle())
			return MakeTextResult("Finish the current editor operation first.", true);
		obj_timeline* tl = args["save_id"].isString() ? FindTimelineByArg(args) : nullptr;
		if (!ClipTimelineSupported(tl) || tl->lock)
			return MakeTextResult("Destination timeline lacks transform channels or is locked.", true);
		RealType first;
		if (!ReadFrame(args, first, true))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		const QFileInfo path(args["path"].toString());
		QFile file(path.absoluteFilePath());
		if (!path.isAbsolute() || !path.isFile() || path.suffix().compare("miframes", Qt::CaseInsensitive) != 0 ||
			!file.open(QIODevice::ReadOnly) || file.size() <= 0 || file.size() > 1024 * 1024)
			return MakeTextResult("Choose a saved local .miframes clip.", true);
		QJsonParseError parseError;
		const auto document = QJsonDocument::fromJson(file.readAll(), &parseError);
		const QJsonObject clip = document.object();
		if (parseError.error != QJsonParseError::NoError || !document.isObject() ||
			clip["format"] != QJsonValue(int(project_format)) || clip["minions_clip"] != QJsonValue(1) ||
			clip["is_model"] != QJsonValue(false) || clip["timeline_type"] != QJsonValue(int(tl->type.ToInt())))
			return MakeTextResult("Apply a saved single-track clip to the same timeline type.", true);
		const double sourceTempo = clip["tempo"].toDouble(-1), targetTempo = global::_app->project_tempo.ToReal();
		const double length = clip["length"].toDouble(-1);
		const QJsonArray keys = clip["keyframes"].toArray();
		if (!std::isfinite(sourceTempo) || sourceTempo <= 0 || !std::isfinite(targetTempo) || targetTempo <= 0 ||
			!ValidKeyframeFrame(length) || keys.isEmpty() || keys.size() > MaxKeyframeBatch)
			return MakeTextResult("Invalid clip timing.", true);

		ArrType positions, values, ids, roots, parts;
		QJsonArray placed;
		double previous = -1, previousTarget = -1;
		for (const QJsonValue& item : keys)
		{
			const double offset = item.toObject()["position"].toDouble(-1);
			const QJsonObject channels = item.toObject()["values"].toObject();
			const double target = first + std::round(offset * targetTempo / sourceTempo);
			if (!ValidKeyframeFrame(offset) || offset <= previous || (previous < 0 && offset != 0) ||
				offset > length || !ValidKeyframeFrame(target) || target <= previousTarget ||
				channels.size() != int(ClipChannels.size()) || FindKeyframe(tl, target))
				return MakeTextResult("Clip frame collision or invalid timing.", true);
			ArrType row;
			for (IntType v = 0; v < e_value_amount; ++v)
				row.Append(tl_value_get_save_id(v, tl->value_default.Value(v)));
			for (IntType channel : ClipChannels)
			{
				VarType value;
				if (!ClipChannelValue(channel, channels[ClipChannelName(channel)], value))
					return MakeTextResult("Invalid clip channel value.", true);
				row[channel] = tl_value_get_save_id(channel, value);
			}
			positions.Append(target - first);
			values.Append(row);
			ids.Append(tl->save_id);
			roots.Append(tl->save_id);
			parts.Append(StringType(""));
			placed.append(target);
			previous = offset;
			previousTarget = target;
		}
		if (previous != length)
			return MakeTextResult("Clip length does not match its final key.", true);

		auto* app = global::_app;
		const IntType oldAmount = app->copy_kf_amount;
		const ArrType oldPositions = app->copy_kf_pos, oldValues = app->copy_kf_value,
			oldIds = app->copy_kf_tl_save_id, oldRoots = app->copy_kf_tl_part_of_save_id,
			oldParts = app->copy_kf_tl_model_part_name;
		QVector<IntType> selectedTimelines, selectedKeys;
		const IntType active = global::tl_edit.ToInt();
		for (IntType id : Object::GetAll(ID_obj_timeline))
			if (ObjType(obj_timeline, id)->selected)
				selectedTimelines.append(id);
		for (IntType id : Object::GetAll(ID_obj_keyframe))
			if (ObjType(obj_keyframe, id)->selected)
				selectedKeys.append(id);
		const auto restore = qScopeGuard([&] {
			app->copy_kf_amount = oldAmount;
			app->copy_kf_pos = oldPositions;
			app->copy_kf_value = oldValues;
			app->copy_kf_tl_save_id = oldIds;
			app->copy_kf_tl_part_of_save_id = oldRoots;
			app->copy_kf_tl_model_part_name = oldParts;
			tl_deselect_all();
			for (IntType id : selectedTimelines)
				if (id != active && ObjTypeOpt(obj_timeline, id))
					tl_select(ScopeAny(id));
			if (selectedTimelines.contains(active) && ObjTypeOpt(obj_timeline, active))
				tl_select(ScopeAny(active));
			for (IntType id : selectedKeys)
				if (ObjTypeOpt(obj_keyframe, id))
					tl_keyframe_select(id);
			app_update_tl_edit(ScopeAny(app->id));
		});
		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(app->id));
		app->copy_kf_amount = keys.size();
		app->copy_kf_pos = positions;
		app->copy_kf_value = values;
		app->copy_kf_tl_save_id = ids;
		app->copy_kf_tl_part_of_save_id = roots;
		app->copy_kf_tl_model_part_name = parts;
		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		action_tl_keyframes_paste(ScopeAny(app->id), first);
		for (const QJsonValue& frame : placed)
			if (!FindKeyframe(tl, frame.toDouble()))
				return MakeTextResult("Native clip paste did not complete.", true);
		return MakeJsonResult(QJsonObject{{"save_id", tl->save_id.ToStr().QStr()}, {"frames", placed},
			{"undo_grouped", true}});
	}


	QJsonObject McpServer::ToolDeleteKeyframe(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		RealType frame;
		if (!ReadFrame(args, frame, true))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		obj_keyframe* kf = FindKeyframe(tl, frame);
		if (!kf)
			return MakeTextResult("Keyframe not found.", true);

		tl_deselect_all();
		tl_keyframe_select(kf->id);
		action_tl_keyframes_remove(ScopeAny(global::_app->id));
		tl->keyframe_value_cache_valid = false;
		tl_update_values(ScopeAny(tl->id));
		tl_update_matrix(ScopeAny(tl->id));
		QJsonObject out;
		out["removed"] = 1;
		out["frame"] = frame;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolDeleteKeyframes(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		QVector<double> frames;
		const QString error = ReadKeyframeDeleteBatch(args["frames"], frames);
		if (!error.isEmpty())
			return MakeTextResult(error, true);
		QJsonObject out{{"save_id", tl->save_id.ToStr().QStr()}, {"undo_grouped", true},
			{"removed", 0}, {"frames", QJsonArray()}};
		if (frames.isEmpty())
			return MakeJsonResult(out);

		QSet<qint64> requested;
		for (double frame : frames)
			requested.insert(qint64(frame));
		QHash<qint64, IntType> found;
		if (List* list = FindList(tl->keyframe_list))
			for (const auto& entry : list->vec)
			{
				obj_keyframe* kf = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
				if (kf && ValidKeyframeFrame(kf->position.ToReal()) &&
					requested.contains(qint64(kf->position.ToReal())))
					found.insert(qint64(kf->position.ToReal()), kf->id);
			}
		for (double frame : frames)
			if (!found.contains(qint64(frame)))
				return MakeTextResult("Keyframe not found: " + QString::number(frame, 'f', 0), true);

		tl_deselect_all();
		QJsonArray removed;
		for (double frame : frames)
		{
			tl_keyframe_select(found.value(qint64(frame)));
			removed.append(frame);
		}
		action_tl_keyframes_remove(ScopeAny(global::_app->id));
		tl->keyframe_value_cache_valid = false;
		tl_update_values(ScopeAny(tl->id));
		tl_update_matrix(ScopeAny(tl->id));
		global::_app->project_changed = true;
		out["removed"] = removed.size();
		out["frames"] = removed;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolAnimationLayers(const QString& name, const QJsonObject& args)
	{
		const auto result = ExecuteAnimationLayerAction(name, args);
		return result.ok() ? MakeJsonResult(result.value) : MakeTextResult(result.error, true);
	}

	QJsonObject McpServer::ToolSetPlayback(const QJsonObject& args)
	{
		for (const QString& key : {QString("marker"), QString("tempo")})
			if (args.contains(key) && (!args[key].isDouble() || !std::isfinite(args[key].toDouble())))
				return MakeTextResult(key + " must be a number.", true);
		if (args.contains("playing") && !args["playing"].isBool())
			return MakeTextResult("playing must be a boolean.", true);
		const QString repeat = args["repeat"].toString().toLower();
		if (args.contains("repeat") && (!args["repeat"].isString() ||
			(repeat != "off" && repeat != "repeat" && repeat != "seamless")))
			return MakeTextResult("repeat must be off, repeat or seamless.", true);

		if (args.contains("tempo") && !AnimationLayersFitTempo(std::max(1.0, args["tempo"].toDouble())))
			return MakeTextResult("Project tempo would exceed the supported animation layer duration.", true);
		if (args.contains("marker"))
			global::_app->timeline_marker = RealType(std::max(0.0, args["marker"].toDouble()));
		if (args.contains("tempo"))
		{
			const RealType tempo = std::max(1.0, args["tempo"].toDouble());
			if (global::_app->project_tempo.ToReal() != tempo)
			{
				QScopedValueRollback<BoolType> separate(global::history_separate, true);
				action_project_tempo(ScopeAny(global::_app->id), tempo, false);
				global::_app->project_changed = true;
			}
		}
		if (args.contains("playing"))
		{
			bool wantPlay = args["playing"].toBool();
			if (wantPlay != bool(global::_app->timeline_playing))
				action_tl_play(ScopeAny(global::_app->id), false);
		}
		if (args.contains("repeat"))
		{
			const bool normal = repeat == "repeat";
			const bool seamless = repeat == "seamless";
			if (bool(global::_app->timeline_repeat) != normal ||
				bool(global::_app->timeline_seamless_repeat) != seamless)
			{
				global::_app->timeline_repeat = normal;
				global::_app->timeline_seamless_repeat = seamless;
				global::_app->project_changed = true;
				if (global::_app->timeline_playing && global::_app->timeline_length > IntType(0))
				{
					global::_app->timeline_playing_start_time = current_time();
					if (global::_app->timeline_marker > global::_app->timeline_length)
						global::_app->timeline_playing_start_marker = IntType(0);
					else
						global::_app->timeline_playing_start_marker = global::_app->timeline_marker;
				}
			}
		}
		if (args.contains("marker"))
			action_tl_play_jump(ScopeAny(global::_app->id));
		app_update_animate(ScopeAny(global::_app->id), false, null_, args["marker"].isDouble());
		return ToolGetAppState();
	}

	QJsonObject McpServer::ToolAddCameraEffect(const QJsonObject& args)
	{
		obj_timeline* cam = FindCameraByArg(args);
		if (!cam)
			return MakeTextResult("Camera timeline not found.", true);

		QString fxName = args["effect"].toString().trimmed().toLower();
		IntType fxType = FindListIndexCI(global::camera_effect_name_list, fxName);
		if (fxType < 0)
			return MakeTextResult("Unknown camera effect: " + fxName, true);

		QSet<IntType> previous = TimelineIds();

		tl_deselect_all();
		tl_select(ScopeAny(cam->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		BoolType ok = action_tl_camera_effect_add(ScopeAny(global::_app->id), fxType);

		obj_timeline* fxTl = nullptr;
		if (ok)
		{
			if (List* tls = FindList(global::_app->project_timeline_list))
			{
				for (IntType i = 0; i < tls->vec.size(); i++)
				{
					IntType id = tls->vec[i].value.ToInt();
					if (previous.contains(id))
						continue;
					obj_timeline* cand = ObjTypeOpt(obj_timeline, id);
					if (cand && cand->type == e_tl_type_CAMERA_EFFECT) { fxTl = cand; break; }
				}
			}
			if (fxTl && args.contains("values") && args["values"].isObject())
			{
				QJsonObject vargs;
				vargs["save_id"] = fxTl->save_id.ToStr().QStr();
				vargs["values"] = args["values"].toObject();
				QJsonObject result = ToolSetTimelineValues(vargs);
				if (result["isError"].toBool())
				{
					QString reason = result["content"].toArray()[0].toObject()["text"].toString();
					return MakeTextResult("Created " + fxTl->save_id.ToStr().QStr() + ", but setting its values failed: " + reason, true);
				}
			}
		}

		QJsonObject out;
		out["ok"] = bool(ok);
		out["camera_save_id"] = cam->save_id.ToStr().QStr();
		out["effect"] = fxName;
		if (fxTl)
			out["effect_save_id"] = fxTl->save_id.ToStr().QStr();
		return MakeJsonResult(out, !ok);
	}

	QJsonObject McpServer::ToolListCameraEffects(const QJsonObject& args)
	{
		obj_timeline* cam = FindCameraByArg(args);
		if (!cam)
			return MakeTextResult("Camera timeline not found.", true);

		QJsonArray arr;
		if (List* tree = FindList(cam->tree_list))
		{
			for (IntType i = 0; i < tree->vec.size(); i++)
			{
				obj_timeline* child = ObjTypeOpt(obj_timeline, tree->vec[i].value.ToInt());
				if (!child || child->type != e_tl_type_CAMERA_EFFECT)
					continue;
				QJsonObject o = SerializeTimelineSummary(child);
				IntType fxt = child->camera_effect_type.ToInt();
				if (List* fnames = FindList(global::camera_effect_name_list))
					if (fxt >= 0 && fxt < fnames->vec.size())
						o["effect"] = fnames->vec[fxt].value.ToStr().QStr();
				arr.append(o);
			}
		}
		QJsonObject out;
		out["camera_save_id"] = cam->save_id.ToStr().QStr();
		out["count"] = arr.size();
		out["effects"] = arr;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolAddModifier(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		QString modName = (args.contains("modifier") ? args["modifier"] : args["type"]).toString().trimmed().toLower();
		IntType modType = FindListIndexCI(global::modifier_name_list, modName);
		if (modType < 0)
			return MakeTextResult("Unknown modifier: " + modName, true);
		if (tl->type == e_tl_type_FOLDER)
		{
			if (!tl_modifier_supported(tl->id, modType))
				return MakeTextResult("Modifier is not supported by a transform controller.", true);
			if (args.contains("values") && !args["values"].isObject())
				return MakeTextResult("values must be an object.", true);
			const QJsonObject values = args["values"].toObject();
			QSet<IntType> seen;
			for (auto it = values.constBegin(); it != values.constEnd(); ++it)
			{
				const IntType vid = FindListIndexCI(global::value_name_list, it.key());
				VarType value;
				if (vid < 0 || seen.contains(vid) || !tl_modifier_value_supported(modType, vid) ||
					!JsonToGmlVar(vid, it.value(), value))
					return MakeTextResult("Invalid controller modifier value: " + it.key(), true);
				if (tl_value_is_obj(vid) && value != null_ &&
					(value == tl->id || tl_has_child(ScopeAny(tl->id), value)))
					return MakeTextResult("Controller constraint cannot target itself or its descendants.", true);
				seen.insert(vid);
			}
		}

		QSet<IntType> previous = TimelineIds();

		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		BoolType ok = action_tl_modifier_add(ScopeAny(global::_app->id), modType);

		obj_timeline* modTl = nullptr;
		if (ok)
		{
			if (List* tls = FindList(global::_app->project_timeline_list))
			{
				for (IntType i = 0; i < tls->vec.size(); i++)
				{
					IntType id = tls->vec[i].value.ToInt();
					if (previous.contains(id))
						continue;
					obj_timeline* cand = ObjTypeOpt(obj_timeline, id);
					if (cand && cand->type == e_tl_type_MODIFIER) { modTl = cand; break; }
				}
			}
			if (modTl && args.contains("values") && args["values"].isObject())
			{
				QJsonObject vargs;
				vargs["save_id"] = modTl->save_id.ToStr().QStr();
				vargs["values"] = args["values"].toObject();
				QJsonObject result = ToolSetTimelineValues(vargs);
				if (result["isError"].toBool())
				{
					QString reason = result["content"].toArray()[0].toObject()["text"].toString();
					return MakeTextResult("Created " + modTl->save_id.ToStr().QStr() + ", but setting its values failed: " + reason, true);
				}
			}
		}

		QJsonObject out;
		out["ok"] = bool(ok);
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["modifier"] = modName;
		if (modTl)
			out["modifier_save_id"] = modTl->save_id.ToStr().QStr();
		return MakeJsonResult(out, !ok);
	}

	QJsonObject McpServer::ToolListModifiers(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		QJsonArray arr;
		if (List* tree = FindList(tl->tree_list))
		{
			for (IntType i = 0; i < tree->vec.size(); i++)
			{
				obj_timeline* child = ObjTypeOpt(obj_timeline, tree->vec[i].value.ToInt());
				if (!child || child->type != e_tl_type_MODIFIER)
					continue;
				QJsonObject o = SerializeTimelineSummary(child);
				IntType mt = child->modifier_type;
				if (List* mnames = FindList(global::modifier_name_list))
					if (mt >= 0 && mt < mnames->vec.size())
						o["modifier"] = mnames->vec[mt].value.ToStr().QStr();
				arr.append(o);
			}
		}
		QJsonObject out;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["count"] = arr.size();
		out["modifiers"] = arr;
		return MakeJsonResult(out);
	}

	static bool LookAtTargetDependsOn(obj_timeline* target, IntType owner);

	static void AppendNativeIKState(obj_timeline* tl, QJsonObject& out)
	{
		auto id = [&](IntType channel) -> QJsonValue {
			const VarType target = tl->value.Value(channel);
			return target == null_ ? QJsonValue(QJsonValue::Null) : QJsonValue(save_id_get(target).ToStr().QStr());
		};
		out["ik_target_save_id"] = id(e_value_IK_TARGET);
		out["ik_pole_save_id"] = id(e_value_IK_TARGET_ANGLE);
		out["ik_blend"] = tl->value.Value(e_value_IK_BLEND).ToReal();
		out["ik_angle_offset"] = tl->value.Value(e_value_IK_ANGLE_OFFSET).ToReal();
		out["bend_ik_target_save_id"] = id(e_value_BEND_IK_TARGET);
		out["bend_ik_influence"] = tl->value.Value(e_value_BEND_IK_INFLUENCE).ToReal();
		QJsonArray joints;
		if (tl->value.Value(e_value_IK_TARGET) != null_ && tl->part_joints_pos.Size() == 3)
		{
			for (IntType i = 0; i < 3; ++i)
			{
				VecType world = point3D_mul_matrix(tl->part_joints_pos.Value(i), tl->matrix_parent_pre_ik);
				const double x = world.Real(X_), y = world.Real(Y_), z = world.Real(Z_);
				if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
				{
					joints = QJsonArray{};
					break;
				}
				joints.append(QJsonArray{x, y, z});
			}
		}
		out["ik_solved_joints_world"] = joints;
	}

	QJsonObject McpServer::ToolConfigureIK(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || tl->type != e_tl_type_MODEL_PART)
			return MakeTextResult("Bodypart timeline not found.", true);

		struct ModifierEdit
		{
			IntType type;
			const char* idKey;
			const char* supportedKey;
			QList<QPair<IntType, VarType>> values;
		};
		ModifierEdit ik{e_modifier_IK, "ik_modifier_save_id", "ik_supported", {}};
		ModifierEdit bend{e_modifier_BEND_IK, "bend_ik_modifier_save_id", "bend_ik_supported", {}};
		QJsonObject out{{"save_id", tl->save_id.ToStr().QStr()}};
		QJsonArray applied;
		const auto read = [&](ModifierEdit& edit, const char* key, IntType vid, bool target, bool blend) {
			if (!args.contains(key))
				return true;
			const QJsonValue input = args[key];
			if (!target && (!input.isDouble() || !std::isfinite(input.toDouble()) ||
				(blend && (input.toDouble() < 0 || input.toDouble() > 1))))
				return false;
			VarType value;
			if (!JsonToGmlVar(vid, input, value))
				return false;
			if (target && value != null_)
			{
				obj_timeline* control = ObjTypeOpt(obj_timeline, value.ToInt());
				if (!control || !control->value_type.IntValue(e_value_type_TRANSFORM_POS) ||
					LookAtTargetDependsOn(control, tl->id))
					return false;
			}
			edit.values.append(qMakePair(vid, value));
			applied.append(DsList(global::value_name_list).Value(vid).ToStr().QStr().toLower());
			return true;
		};

		const bool createTarget = args.contains("ik_target_position");
		const bool createPole = args.contains("ik_pole_position");
		const bool legacyPole = args.contains("ik_target_angle_save_id");
		const bool namedPole = args.contains("ik_pole_save_id");
		if ((createTarget && args.contains("ik_target_save_id")) ||
			(createPole && (legacyPole || namedPole)) || (legacyPole && namedPole) ||
			(args.contains("controller_parent_save_id") && !createTarget && !createPole) ||
			(args.contains("ik_target_name") && !createTarget) || (args.contains("ik_pole_name") && !createPole))
			return MakeTextResult("Specify one source for each IK control and use names or parent only when creating controls.", true);
		if (!read(ik, "ik_target_save_id", e_value_IK_TARGET, true, false) ||
			!read(ik, "ik_blend", e_value_IK_BLEND, false, true) ||
			!read(ik, "ik_target_angle_save_id", e_value_IK_TARGET_ANGLE, true, false) ||
			!read(ik, "ik_pole_save_id", e_value_IK_TARGET_ANGLE, true, false) ||
			!read(ik, "ik_angle_offset", e_value_IK_ANGLE_OFFSET, false, false) ||
			!read(bend, "bend_ik_target_save_id", e_value_BEND_IK_TARGET, true, false) ||
			!read(bend, "bend_ik_influence", e_value_BEND_IK_INFLUENCE, false, true))
			return MakeTextResult("Invalid IK target, angle or blend.", true);

		for (ModifierEdit* edit : {&ik, &bend})
		{
			const bool supported = tl_modifier_supported(tl->id, edit->type) != 0;
			out[edit->supportedKey] = supported;
			const VarType id = tl_modifier_find(tl->id, edit->type);
			out[edit->idKey] = id == null_ ? QJsonValue(QJsonValue::Null) : QJsonValue(save_id_get(id).ToStr().QStr());
			if ((!edit->values.isEmpty() || (edit == &ik && (createTarget || createPole))) && !supported)
				return MakeTextResult(QString(edit->supportedKey) + " is false for this bodypart.", true);
			if (!edit->values.isEmpty() || (edit == &ik && (createTarget || createPole)))
				if (obj_timeline* modifier = id == null_ ? nullptr : ObjTypeOpt(obj_timeline, id.ToInt());
					modifier && (modifier->lock || modifier->hide > 0))
					return MakeTextResult("Unlock and show the existing IK modifier before editing.", true);
		}
		out["undo_grouped"] = false;
		if (applied.isEmpty() && !createTarget && !createPole)
		{
			AppendNativeIKState(tl, out);
			return MakeJsonResult(out);
		}
		if (tl->lock || global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing || global::history_undo || global::history_redo)
			return MakeTextResult("Bodypart must be unlocked and the editor must be idle.", true);
		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);

		struct Control {
			const char* positionKey;
			const char* nameKey;
			const char* defaultName;
			IntType channel;
			QJsonArray position;
			QString name;
		};
		Control controls[]{
			{"ik_target_position", "ik_target_name", "IK target", e_value_IK_TARGET, {}, {}},
			{"ik_pole_position", "ik_pole_name", "IK pole", e_value_IK_TARGET_ANGLE, {}, {}}
		};
		VarType parent = global::_app->id;
		if (args.contains("controller_parent_save_id"))
		{
			const QJsonValue input = args["controller_parent_save_id"];
			if (!input.isString() || input.toString().isEmpty())
				return MakeTextResult("controller_parent_save_id must identify an independent folder or root.", true);
			if (input.toString() != "root")
			{
				parent = save_id_find(StringType(input.toString()));
				obj_timeline* folder = parent == null_ ? nullptr : ObjTypeOpt(obj_timeline, parent.ToInt());
				if (!folder || folder->type != e_tl_type_FOLDER || folder->lock || LookAtTargetDependsOn(folder, tl->id))
					return MakeTextResult("controller_parent_save_id must identify an unlocked independent folder.", true);
			}
		}
		for (Control& control : controls)
		{
			if (!args.contains(control.positionKey))
				continue;
			if (!IsNumericPoint(args[control.positionKey], 3))
				return MakeTextResult("IK control position requires three native coordinates.", true);
			control.position = args[control.positionKey].toArray();
			for (const QJsonValue& component : control.position)
				if (!std::isfinite(component.toDouble()) || std::abs(component.toDouble()) > no_limit)
					return MakeTextResult("IK control position is outside the native range.", true);
			control.name = args.contains(control.nameKey) ? args[control.nameKey].toString().trimmed() : QString(control.defaultName);
			if ((args.contains(control.nameKey) && !args[control.nameKey].isString()) ||
				control.name.isEmpty() || control.name.size() > 128)
				return MakeTextResult("IK control name must contain 1 to 128 characters.", true);
		}

		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		QJsonArray createdControllers;
		for (const Control& control : controls)
		{
			if (control.position.isEmpty())
				continue;
			const QSet<IntType> previous = TimelineIds();
			action_tl_folder(ScopeAny(global::_app->id), parent, StringType(control.name));
			obj_timeline* created = global::tl_edit == null_ || previous.contains(global::tl_edit.ToInt()) ?
				nullptr : ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
			if (!created)
			{
				out["created_controllers"] = createdControllers;
				out["error"] = "Failed to create IK controller.";
				return MakeJsonResult(out, true);
			}
			createdControllers.append(QJsonObject{{"save_id", created->save_id.ToStr().QStr()},
				{"role", control.channel == e_value_IK_TARGET ? "target" : "pole"}});
			QList<QPair<IntType, VarType>> edits;
			for (IntType axis = 0; axis < 3; ++axis)
				edits.append(qMakePair(IntType(e_value_POS_X + axis), VarType(control.position[int(axis)].toDouble())));
			if (!ApplyTimelineEdits(created, 0, true, edits))
			{
				out["created_controllers"] = createdControllers;
				out["error"] = "Created IK controller but failed to position it.";
				return MakeJsonResult(out, true);
			}
			ik.values.append(qMakePair(control.channel, VarType(created->id)));
			applied.append(DsList(global::value_name_list).Value(control.channel).ToStr().QStr().toLower());
		}
		out["created_controllers"] = createdControllers;
		QJsonArray completed;
		for (ModifierEdit* edit : {&ik, &bend})
		{
			if (edit->values.isEmpty())
				continue;
			VarType id = tl_modifier_find(tl->id, edit->type);
			if (id == null_)
			{
				tl_deselect_all();
				tl_select(ScopeAny(tl->id));
				app_update_tl_edit(ScopeAny(global::_app->id));
				if (action_tl_modifier_add(ScopeAny(global::_app->id), edit->type))
					id = tl_modifier_find(tl->id, edit->type);
			}
			obj_timeline* modifier = id == null_ ? nullptr : ObjTypeOpt(obj_timeline, id.ToInt());
			if (!modifier || !ApplyTimelineEdits(modifier, frame, args.contains("frame") || modifier->animated, edit->values))
			{
				out["completed_modifiers"] = completed;
				out["error"] = "Failed to create or edit IK modifier.";
				return MakeJsonResult(out, true);
			}
			out[edit->idKey] = modifier->save_id.ToStr().QStr();
			completed.append(out[edit->idKey]);
		}
		tl_modifier_apply(tl->id);
		tl_update_matrix(ScopeAny(tl->id));
		out["frame"] = frame;
		out["applied"] = applied;
		out["completed_modifiers"] = completed;
		AppendNativeIKState(tl, out);
		return MakeJsonResult(out);
	}

	static bool LookAtTargetDependsOn(obj_timeline* target, IntType owner)
	{
		QVector<IntType> pending{target->id};
		QSet<IntType> seen;
		for (int i = 0; i < pending.size(); ++i)
		{
			const IntType id = pending[i];
			if (id == owner)
				return true;
			if (seen.contains(id))
				continue;
			seen.insert(id);
			obj_timeline* tl = ObjTypeOpt(obj_timeline, id);
			if (!tl)
				continue;
			if (tl->parent != global::_app->id && tl->parent != null_)
				pending.append(tl->parent.ToInt());
			const ArrType targets = tl_constraint_matrix_targets(id);
			for (IntType j = 0; j < targets.Size(); ++j)
				pending.append(targets.IntValue(j));
		}
		return false;
	}

	QJsonObject McpServer::ToolConfigureLookAt(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		const bool supported = tl_modifier_supported(tl->id, e_modifier_LOOK_AT) != 0;
		VarType modifierId = tl_modifier_find(tl->id, e_modifier_LOOK_AT);
		QJsonObject out{{"save_id", tl->save_id.ToStr().QStr()}, {"supported", supported},
			{"modifier_save_id", modifierId == null_ ? QJsonValue(QJsonValue::Null) : QJsonValue(save_id_get(modifierId).ToStr().QStr())},
			{"undo_grouped", false}};

		obj_timeline* current = modifierId == null_ ? nullptr : ObjTypeOpt(obj_timeline, modifierId.ToInt());
		if (current)
		{
			const VarType target = current->value.Value(e_value_LOOK_AT_TARGET);
			out["target_save_id"] = target == null_ ? QJsonValue(QJsonValue::Null) : QJsonValue(save_id_get(target).ToStr().QStr());
			out["blend"] = current->value.Value(e_value_LOOK_AT_BLEND).ToReal();
			out["angular_offset"] = QJsonArray{current->value.Value(e_value_LOOK_AT_OFFSET_X).ToReal(),
				current->value.Value(e_value_LOOK_AT_OFFSET_Y).ToReal(), current->value.Value(e_value_LOOK_AT_OFFSET_Z).ToReal()};
			out["enabled"] = !(current->hide > 0);
		}
		const bool existingTarget = args.contains("target_save_id");
		const bool createTarget = args.contains("target_position");
		const bool offset = args.contains("angular_offset");
		const bool blend = args.contains("blend");
		if (!existingTarget && !createTarget && !offset && !blend)
			return MakeJsonResult(out);
		if (!supported || tl->lock || global::frame_inline_target != null_ || global::_app->window_state != "" ||
			global::_app->window_busy != "" || global::_app->timeline_playing || global::history_undo || global::history_redo)
			return MakeTextResult("Timeline must support Look-at, be unlocked, and the editor must be idle.", true);
		if (current && (current->lock || current->hide > 0))
			return MakeTextResult("Unlock and show the existing Look-at modifier before editing.", true);
		if ((existingTarget && createTarget) || (args.contains("target_name") && !createTarget))
			return MakeTextResult("Specify either an existing target or a new target position.", true);
		if (modifierId == null_ && !existingTarget && !createTarget)
			return MakeTextResult("A new Look-at modifier requires a target.", true);
		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		auto pointValid = [](const QJsonValue& value) {
			if (!IsNumericPoint(value, 3))
				return false;
			for (const QJsonValue& component : value.toArray())
				if (!std::isfinite(component.toDouble()))
					return false;
			return true;
		};
		if ((createTarget && !pointValid(args["target_position"])) || (offset && !pointValid(args["angular_offset"])) ||
			(blend && (!args["blend"].isDouble() || !std::isfinite(args["blend"].toDouble()) ||
				args["blend"].toDouble() < 0 || args["blend"].toDouble() > 1)))
			return MakeTextResult("Invalid Look-at position, angular offset or blend.", true);
		const QString name = args.contains("target_name") ? args["target_name"].toString().trimmed() : QString("Look-at target");
		if (createTarget && ((args.contains("target_name") && !args["target_name"].isString()) || name.isEmpty() || name.size() > 128))
			return MakeTextResult("Target name must contain 1 to 128 characters.", true);

		VarType target = null_;
		if (existingTarget)
		{
			const QJsonValue input = args["target_save_id"];
			if (!input.isNull() && (!input.isString() || input.toString().isEmpty()))
				return MakeTextResult("target_save_id must be a timeline save_id, 'none', or null.", true);
			if (!input.isNull() && input.toString() != "none")
			{
				target = save_id_find(StringType(input.toString()));
				obj_timeline* obj = target == null_ ? nullptr : ObjTypeOpt(obj_timeline, target.ToInt());
				if (!obj || !obj->value_type.IntValue(e_value_type_TRANSFORM_POS) || LookAtTargetDependsOn(obj, tl->id))
					return MakeTextResult("Look-at target must be an independent transform timeline.", true);
			}
			else if (modifierId == null_)
				return MakeJsonResult(out);
		}

		QScopedValueRollback<BoolType> separate(global::history_separate, true);
		if (createTarget)
		{
			const QSet<IntType> previous = TimelineIds();
			action_tl_folder(ScopeAny(global::_app->id), global::_app->id, StringType(name));
			obj_timeline* created = global::tl_edit == null_ || previous.contains(global::tl_edit.ToInt()) ?
				nullptr : ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
			if (!created)
				return MakeTextResult("Could not create target controller.", true);
			out["created_target_save_id"] = created->save_id.ToStr().QStr();
			const QJsonArray position = args["target_position"].toArray();
			QList<QPair<IntType, VarType>> edits;
			for (IntType axis = 0; axis < 3; ++axis)
				edits.append(qMakePair(IntType(e_value_POS_X + axis), VarType(position[int(axis)].toDouble())));
			if (!ApplyTimelineEdits(created, 0, true, edits))
			{
				out["error"] = "Created target but failed to position it.";
				return MakeJsonResult(out, true);
			}
			target = created->id;
		}

		QList<QPair<IntType, VarType>> edits;
		if (existingTarget || createTarget)
			edits.append(qMakePair(IntType(e_value_LOOK_AT_TARGET), target));
		if (offset)
		{
			const QJsonArray angles = args["angular_offset"].toArray();
			for (IntType axis = 0; axis < 3; ++axis)
				edits.append(qMakePair(IntType(e_value_LOOK_AT_OFFSET_X + axis), VarType(angles[int(axis)].toDouble())));
		}
		if (blend || modifierId == null_)
			edits.append(qMakePair(IntType(e_value_LOOK_AT_BLEND), VarType(blend ? args["blend"].toDouble() : 1.0)));
		if (modifierId == null_)
		{
			tl_deselect_all();
			tl_select(ScopeAny(tl->id));
			app_update_tl_edit(ScopeAny(global::_app->id));
			if (action_tl_modifier_add(ScopeAny(global::_app->id), e_modifier_LOOK_AT))
				modifierId = tl_modifier_find(tl->id, e_modifier_LOOK_AT);
		}
		obj_timeline* modifier = modifierId == null_ ? nullptr : ObjTypeOpt(obj_timeline, modifierId.ToInt());
		if (!modifier || !ApplyTimelineEdits(modifier, frame, args.contains("frame") || modifier->animated, edits))
		{
			out["error"] = "Failed to create or edit native Look-at modifier.";
			return MakeJsonResult(out, true);
		}
		tl_modifier_apply(tl->id);
		tl_update_matrix(ScopeAny(tl->id));
		out["modifier_save_id"] = modifier->save_id.ToStr().QStr();
		out["frame"] = frame;
		out["enabled"] = true;
		out["blend"] = modifier->value.Value(e_value_LOOK_AT_BLEND).ToReal();
		out["angular_offset"] = QJsonArray{modifier->value.Value(e_value_LOOK_AT_OFFSET_X).ToReal(),
			modifier->value.Value(e_value_LOOK_AT_OFFSET_Y).ToReal(), modifier->value.Value(e_value_LOOK_AT_OFFSET_Z).ToReal()};
		out["target_save_id"] = modifier->value.Value(e_value_LOOK_AT_TARGET) == null_ ? QJsonValue(QJsonValue::Null) :
			QJsonValue(save_id_get(modifier->value.Value(e_value_LOOK_AT_TARGET)).ToStr().QStr());
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolCapturePose(const QJsonObject& args)
	{
		const auto result = CaptureNativePose(FindTimelineByArg(args));
		return result.error.isEmpty() ? MakeJsonResult(result.value) : MakeTextResult(result.error, true);
	}

	QJsonObject McpServer::ToolApplyPose(const QJsonObject& args)
	{
		RealType frame;
		if (!ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		if (args.contains("grouped") && !args["grouped"].isBool())
			return MakeTextResult("grouped must be a boolean.", true);
		const auto result = ApplyNativePose(FindTimelineByArg(args), args["pose"].toObject(), frame, args["grouped"].toBool(false));
		return result.error.isEmpty() || !result.value.isEmpty() ? MakeJsonResult(result.value, !result.error.isEmpty()) :
			MakeTextResult(result.error, true);
	}

	QJsonObject McpServer::ToolMirrorPose(const QJsonObject& args)
	{
		const bool apply = args["apply"].toBool(false);
		if ((args.contains("apply") && !args["apply"].isBool()) ||
			(args.contains("pose") && !args["pose"].isObject()) || (args.contains("frame") && !apply) ||
			(args.contains("grouped") && (!apply || !args["grouped"].isBool())))
			return MakeTextResult("Provide a pose object and optional apply flag; frame requires apply.", true);
		RealType frame;
		if (apply && !ReadFrame(args, frame))
			return MakeTextResult("frame must be a nonnegative integer.", true);
		obj_timeline* root = FindTimelineByArg(args);
		QJsonObject pose = args["pose"].toObject();
		if (!args.contains("pose"))
		{
			const auto captured = CaptureNativePose(root);
			if (!captured.error.isEmpty())
				return MakeTextResult(captured.error, true);
			pose = captured.value["pose"].toObject();
		}
		auto result = MirrorNativePose(root, pose);
		if (!result.error.isEmpty())
			return MakeTextResult(result.error, true);
		if (apply)
		{
			const auto applied = ApplyNativePose(root, result.value["pose"].toObject(), frame, args["grouped"].toBool(false));
			if (!applied.error.isEmpty())
			{
				result.value["applied"] = applied.value;
				result.value["error"] = applied.error;
				return MakeJsonResult(result.value, true);
			}
			result.value["applied"] = applied.value;
		}
		return MakeJsonResult(result.value);
	}

	QJsonObject McpServer::ToolPoseLibrary(const QJsonObject& args)
	{
		const auto result = ExecutePoseLibraryAction(args);
		return result.error.isEmpty() || !result.value.isEmpty() ? MakeJsonResult(result.value, !result.error.isEmpty()) :
			MakeTextResult(result.error, true);
	}

	QJsonObject McpServer::ToolConfigureParticles(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || tl->type != e_tl_type_PARTICLE_SPAWNER || tl->temp == null_)
			return MakeTextResult("Particle spawner timeline not found.", true);
		obj_template* tmp = ObjTypeOpt(obj_template, tl->temp.ToInt());
		if (!tmp)
			return MakeTextResult("Particle template not found.", true);

		for (const QString& key : {QString("spawn_constant"), QString("spawn_region_use"),
			QString("destroy_at_time"), QString("destroy_at_amount")})
			if (args.contains(key) && !args[key].isBool())
				return MakeTextResult(key + " must be a boolean.", true);
		for (const QString& key : {QString("spawn_amount"), QString("spawn_region_sphere_radius"),
			QString("spawn_region_cube_size"), QString("spawn_region_path_radius"),
			QString("destroy_at_time_seconds"), QString("destroy_at_amount_val")})
			if (args.contains(key) && (!args[key].isDouble() || !std::isfinite(args[key].toDouble())))
				return MakeTextResult(key + " must be a number.", true);

		QString region = args["spawn_region_type"].toString().toLower();
		if (args.contains("spawn_region_type") && (!args["spawn_region_type"].isString() ||
			(region != "sphere" && region != "cube" && region != "box" && region != "path")))
			return MakeTextResult("spawn_region_type must be sphere, cube, box or path.", true);
		std::array<RealType, 3> box{};
		if (args.contains("spawn_region_box_size"))
		{
			const QJsonArray values = args["spawn_region_box_size"].toArray();
			if (!args["spawn_region_box_size"].isArray() || values.size() != 3)
				return MakeTextResult("spawn_region_box_size must contain three numbers [x, y, z].", true);
			for (int axis = 0; axis < 3; axis++)
			{
				if (!values[axis].isDouble() || !std::isfinite(values[axis].toDouble()))
					return MakeTextResult("spawn_region_box_size must contain three numbers [x, y, z].", true);
				box[axis] = std::max(0.0, values[axis].toDouble());
			}
		}
		IntType path = null_;
		if (args.contains("spawn_region_path_save_id") && !args["spawn_region_path_save_id"].isNull())
		{
			if (!args["spawn_region_path_save_id"].isString())
				return MakeTextResult("spawn_region_path_save_id must be a path save_id or null.", true);
			const QString sid = args["spawn_region_path_save_id"].toString().trimmed();
			const VarType found = save_id_find(StringType(sid));
			obj_timeline* target = found != null_ ? ObjTypeOpt(obj_timeline, found.ToInt()) : nullptr;
			if (!target || target->type != e_tl_type_PATH)
				return MakeTextResult("Path timeline not found: " + sid, true);
			path = target->id;
		}

		bool changed = false;
		auto setBool = [&](const QString& key, VarType& field)
		{
			if (args.contains(key) && bool(field) != args[key].toBool())
			{
				field = BoolType(args[key].toBool());
				changed = true;
			}
		};
		auto setNumber = [&](const QString& key, VarType& field, RealType minimum = 0.0)
		{
			if (args.contains(key))
			{
				const RealType value = std::max(minimum, args[key].toDouble());
				if (field.ToReal() != value)
				{
					field = value;
					changed = true;
				}
			}
		};

		setBool("spawn_constant", tmp->pc_spawn_constant);
		setNumber("spawn_amount", tmp->pc_spawn_amount);
		setBool("spawn_region_use", tmp->pc_spawn_region_use);
		if (args.contains("spawn_region_type") && tmp->pc_spawn_region_type.ToStr().QStr() != region)
		{
			tmp->pc_spawn_region_type = StringType(region);
			changed = true;
		}
		setNumber("spawn_region_sphere_radius", tmp->pc_spawn_region_sphere_radius);
		setNumber("spawn_region_cube_size", tmp->pc_spawn_region_cube_size);
		if (args.contains("spawn_region_box_size"))
			for (int axis = 0; axis < 3; axis++)
				if (tmp->pc_spawn_region_box_size.Value(axis).ToReal() != box[axis])
				{
					tmp->pc_spawn_region_box_size[axis] = box[axis];
					changed = true;
				}
		if (args.contains("spawn_region_path_save_id") && tmp->pc_spawn_region_path != path)
		{
			tmp->pc_spawn_region_path = path;
			changed = true;
		}
		setNumber("spawn_region_path_radius", tmp->pc_spawn_region_path_radius);
		setBool("destroy_at_time", tmp->pc_destroy_at_time);
		setNumber("destroy_at_time_seconds", tmp->pc_destroy_at_time_seconds);
		setBool("destroy_at_amount", tmp->pc_destroy_at_amount);
		setNumber("destroy_at_amount_val", tmp->pc_destroy_at_amount_val, 1.0);

		if (changed)
		{
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonObject out;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["spawn_constant"] = bool(tmp->pc_spawn_constant);
		out["spawn_amount"] = tmp->pc_spawn_amount.ToReal();
		out["spawn_region_use"] = bool(tmp->pc_spawn_region_use);
		out["spawn_region_type"] = tmp->pc_spawn_region_type.ToStr().QStr();
		out["spawn_region_sphere_radius"] = tmp->pc_spawn_region_sphere_radius.ToReal();
		out["spawn_region_cube_size"] = tmp->pc_spawn_region_cube_size.ToReal();
		out["spawn_region_box_size"] = QJsonArray{
			tmp->pc_spawn_region_box_size.Value(X_).ToReal(),
			tmp->pc_spawn_region_box_size.Value(Y_).ToReal(),
			tmp->pc_spawn_region_box_size.Value(Z_).ToReal()};
		out["spawn_region_path_save_id"] = QJsonValue(QJsonValue::Null);
		if (tmp->pc_spawn_region_path != null_)
			if (obj_timeline* target = ObjTypeOpt(obj_timeline, tmp->pc_spawn_region_path.ToInt()))
				if (target->type == e_tl_type_PATH)
					out["spawn_region_path_save_id"] = target->save_id.ToStr().QStr();
		out["spawn_region_path_radius"] = tmp->pc_spawn_region_path_radius.ToReal();
		out["destroy_at_time"] = bool(tmp->pc_destroy_at_time);
		out["destroy_at_time_seconds"] = tmp->pc_destroy_at_time_seconds.ToReal();
		out["destroy_at_amount"] = bool(tmp->pc_destroy_at_amount);
		out["destroy_at_amount_val"] = tmp->pc_destroy_at_amount_val.ToReal();
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetPlanarMirror(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || tl->type != e_tl_type_SURFACE)
			return MakeTextResult("Surface timeline not found.", true);
		if (args.contains("enabled") && !args["enabled"].isBool())
			return MakeTextResult("enabled must be a boolean.", true);

		bool changed = false;
		if (args.contains("enabled"))
		{
			BoolType enabled = args["enabled"].toBool();
			if (BoolType(tl->planar_mirror) != enabled)
			{
				VarType hobj = history_save_var_start(ScopeAny(global::_app->id), ID_action_tl_planar_mirror, false);
				history_save_var(ScopeAny(hobj.ToInt()), tl->id, tl->planar_mirror, enabled);
				tl->planar_mirror = enabled;
				changed = true;
			}
		}
		if (args.contains("mix")) { tl->planar_mirror_mix = std::clamp(args["mix"].toDouble(), 0.0, 1.0); changed = true; }
		if (args.contains("roughness")) { tl->planar_mirror_roughness = std::clamp(args["roughness"].toDouble(), 0.0, 1.0); changed = true; }
		if (args.contains("tint")) { tl->planar_mirror_tint = ParseColorValue(args["tint"], tl->planar_mirror_tint.ToInt()); changed = true; }
		if (changed)
		{
			global::_app->project_changed = true;
			render_world_changed();
		}
		return ToolGetTimeline(args);
	}

	QJsonObject McpServer::ToolConfigureSmokeSimulation(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		if (args.contains("enabled")) tl->smoke_sim_enabled = BoolType(args["enabled"].toBool());
		if (args.contains("emit")) tl->smoke_sim_emit = BoolType(args["emit"].toBool());
		if (args.contains("live_preview")) tl->smoke_sim_live_preview = BoolType(args["live_preview"].toBool());
		if (args.contains("density")) tl->smoke_sim_density = std::clamp(args["density"].toDouble(), 0.0, 5.0);
		if (args.contains("buoyancy")) tl->smoke_sim_buoyancy = std::clamp(args["buoyancy"].toDouble(), -2.0, 5.0);
		if (args.contains("dissipation")) tl->smoke_sim_dissipation = std::clamp(args["dissipation"].toDouble(), 0.5, 1.0);
		if (args.contains("resolution")) tl->smoke_sim_resolution = std::clamp(args["resolution"].toDouble(), 8.0, 64.0);

		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		if (args.contains("reset") && args["reset"].toBool())
			action_tl_frame_smoke_reset();
		if (args.contains("bake") && args["bake"].toBool())
			action_tl_frame_smoke_bake();

		global::_app->project_changed = true;
		render_world_changed();
		return ToolGetTimeline(args);
	}

	QJsonObject McpServer::ToolGetColorGrading()
	{
		const auto& names = global::render_tonemapper_names;
		const IntType current = global::_app->project_render_tonemapper.ToInt();
		QJsonArray tonemappers;
		for (IntType i = 0; i < names.Size(); ++i)
			tonemappers.append(names.Value(i).ToStr().QStr());

		QJsonObject out;
		out["scope"] = "project";
		out["tonemapper"] = current >= 0 && current < names.Size() ?
			QJsonValue(names.Value(current).ToStr().QStr()) : QJsonValue(QJsonValue::Null);
		out["tonemappers"] = tonemappers;
		out["exposure"] = global::_app->project_render_exposure.ToReal();
		out["gamma"] = global::_app->project_render_gamma.ToReal();
		out["warmth"] = global::_app->project_grade_warmth;
		out["lift"] = global::_app->project_grade_lift;
		out["grade_gamma"] = global::_app->project_grade_gamma;
		out["gain"] = global::_app->project_grade_gain;
		out["lift_color"] = ColorToHex(global::_app->project_grade_lift_color);
		out["grade_gamma_color"] = ColorToHex(global::_app->project_grade_gamma_color);
		out["gain_color"] = ColorToHex(global::_app->project_grade_gain_color);
		out["contrast"] = global::_app->project_grade_contrast;
		out["contrast_pivot"] = global::_app->project_grade_pivot;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetColorGrading(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);

		auto* app = global::_app;
		IntType tonemapper = app->project_render_tonemapper.ToInt();
		const IntType oldTonemapper = tonemapper;
		double exposure = app->project_render_exposure.ToReal();
		double gamma = app->project_render_gamma.ToReal();
		double warmth = app->project_grade_warmth;
		double lift = app->project_grade_lift;
		double gradeGamma = app->project_grade_gamma;
		double gain = app->project_grade_gain;
		IntType liftColor = app->project_grade_lift_color;
		IntType gammaColor = app->project_grade_gamma_color;
		IntType gainColor = app->project_grade_gain_color;
		double contrast = app->project_grade_contrast;
		double contrastPivot = app->project_grade_pivot;

		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
		{
			if (it.key() == "tonemapper")
			{
				if (!it.value().isString())
					return MakeTextResult("tonemapper must be a name from get_color_grading.", true);
				const auto& names = global::render_tonemapper_names;
				const QString name = it.value().toString().trimmed().toLower();
				IntType match = -1;
				for (IntType i = 0; i < names.Size(); ++i)
					if (names.Value(i).ToStr().QStr() == name)
					{
						match = i;
						break;
					}
				if (match < 0)
					return MakeTextResult("Unknown tonemapper: " + name, true);
				tonemapper = match;
			}
			else if (it.key() == "exposure" || it.key() == "gamma")
			{
				const double value = it.value().toDouble();
				if (!it.value().isDouble() || !std::isfinite(value) || value < 0 || value > no_limit)
					return MakeTextResult("Invalid " + it.key() + ".", true);
				if (it.key() == "exposure")
					exposure = value;
				else
					gamma = value;
			}
			else if (it.key() == "warmth")
			{
				const double value = it.value().toDouble();
				if (!it.value().isDouble() || !std::isfinite(value) || value < -1.0 || value > 1.0)
					return MakeTextResult("warmth must be between -1 and 1.", true);
				warmth = value;
			}
			else if (it.key() == "lift" || it.key() == "grade_gamma" || it.key() == "gain")
			{
				const double value = it.value().toDouble();
				const double minimum = it.key() == "lift" ? -1.0 : (it.key() == "grade_gamma" ? 0.1 : 0.0);
				const double maximum = it.key() == "lift" ? 1.0 : 4.0;
				if (!it.value().isDouble() || !std::isfinite(value) || value < minimum || value > maximum)
					return MakeTextResult("Invalid " + it.key() + ".", true);
				if (it.key() == "lift")
					lift = value;
				else if (it.key() == "grade_gamma")
					gradeGamma = value;
				else
					gain = value;
			}
			else if (it.key() == "lift_color" || it.key() == "grade_gamma_color" || it.key() == "gain_color")
			{
				IntType color = c_white;
				if (!it.value().isString() || !project_grade_parse_color(StringType(it.value().toString()), color))
					return MakeTextResult(it.key() + " must be #RRGGBB.", true);
				if (it.key() == "lift_color")
					liftColor = color;
				else if (it.key() == "grade_gamma_color")
					gammaColor = color;
				else
					gainColor = color;
			}
			else if (it.key() == "contrast" || it.key() == "contrast_pivot")
			{
				const double value = it.value().toDouble();
				const double maximum = it.key() == "contrast" ? 4.0 : 1.0;
				if (!it.value().isDouble() || !std::isfinite(value) || value < 0.0 || value > maximum)
					return MakeTextResult("Invalid " + it.key() + ".", true);
				if (it.key() == "contrast")
					contrast = value;
				else
					contrastPivot = value;
			}
			else
				return MakeTextResult("Unknown grading control: " + it.key(), true);
		}

		const bool changeTone = tonemapper != oldTonemapper;
		const bool changeExposure = exposure != app->project_render_exposure.ToReal();
		const bool changeGamma = gamma != app->project_render_gamma.ToReal();
		const bool changeWarmth = warmth != app->project_grade_warmth;
		const bool changeLift = lift != app->project_grade_lift;
		const bool changeGradeGamma = gradeGamma != app->project_grade_gamma;
		const bool changeGain = gain != app->project_grade_gain;
		const bool changeLiftColor = liftColor != app->project_grade_lift_color;
		const bool changeGammaColor = gammaColor != app->project_grade_gamma_color;
		const bool changeGainColor = gainColor != app->project_grade_gain_color;
		const bool changeContrast = contrast != app->project_grade_contrast;
		const bool changeContrastPivot = contrastPivot != app->project_grade_pivot;
		if (changeTone || changeExposure || changeGamma || changeWarmth || changeLift || changeGradeGamma || changeGain ||
			changeLiftColor || changeGammaColor || changeGainColor || changeContrast || changeContrastPivot)
		{
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			if (changeTone)
				action_project_render_tonemapper(ScopeAny(app->id), tonemapper);
			if (changeExposure)
				action_project_render_exposure(ScopeAny(app->id), RealType(exposure), IntType(0));
			if (changeGamma)
				action_project_render_gamma(ScopeAny(app->id), RealType(gamma), IntType(0));
			if (changeWarmth)
				action_project_grade_warmth(ScopeAny(app->id), RealType(warmth), IntType(0));
			if (changeLift)
				action_project_grade_lift(ScopeAny(app->id), RealType(lift), IntType(0));
			if (changeGradeGamma)
				action_project_grade_gamma(ScopeAny(app->id), RealType(gradeGamma), IntType(0));
			if (changeGain)
				action_project_grade_gain(ScopeAny(app->id), RealType(gain), IntType(0));
			if (changeLiftColor)
				action_project_grade_lift_color(ScopeAny(app->id), liftColor);
			if (changeGammaColor)
				action_project_grade_gamma_color(ScopeAny(app->id), gammaColor);
			if (changeGainColor)
				action_project_grade_gain_color(ScopeAny(app->id), gainColor);
			if (changeContrast)
				action_project_grade_contrast(ScopeAny(app->id), RealType(contrast), IntType(0));
			if (changeContrastPivot)
				action_project_grade_pivot(ScopeAny(app->id), RealType(contrastPivot), IntType(0));
			app->project_changed = true;
			view_changed();
		}
		return ToolGetColorGrading();
	}

	QJsonObject McpServer::ToolGetGradePreset(const QJsonObject& args)
	{
		if (!args.isEmpty())
			return MakeTextResult("get_grade_preset takes no arguments.", true);
		return MakeJsonResult(project_grade_preset());
	}

	QJsonObject McpServer::ToolApplyGradePreset(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		if (args.size() != 1 || !args.contains("preset"))
			return MakeTextResult("Expected one preset object or null to reset.", true);
		const QJsonValue preset = args.value("preset");
		ArrType values;
		if (preset.isNull())
			values = project_grade_default();
		else if (!preset.isObject() || !project_grade_parse_preset(preset.toObject(), values))
			return MakeTextResult("Invalid version 1 creative grade preset.", true);
		const BoolType changed = action_project_grade_apply(ScopeAny(global::_app->id), values);
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"preset", project_grade_preset()}});
	}

	QJsonObject McpServer::ToolExportGradePreset(const QJsonObject& args)
	{
		if (args.size() != 1 || !args["output_path"].isString() || args["output_path"].toString().isEmpty())
			return MakeTextResult("Expected output_path.", true);
		const QJsonObject preset = project_grade_preset();
		QString written, error;
		if (!GradePresetFile::Write(args["output_path"].toString(), preset, written, error))
			return MakeTextResult(error, true);
		return MakeJsonResult(QJsonObject{{"saved", true}, {"path", written}, {"preset", preset}});
	}

	QJsonObject McpServer::ToolImportGradePreset(const QJsonObject& args)
	{
		if (global::frame_inline_target != null_)
			return MakeTextResult("Finish the active inline edit first.", true);
		if (args.size() != 1 || !args["path"].isString() || args["path"].toString().isEmpty())
			return MakeTextResult("Expected path.", true);
		ArrType values;
		QString error;
		if (!GradePresetFile::Read(args["path"].toString(), values, error))
			return MakeTextResult(error, true);
		const BoolType changed = action_project_grade_apply(ScopeAny(global::_app->id), values);
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"preset", project_grade_preset()}});
	}

	QJsonObject McpServer::ToolGetRenderCapabilities(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "preset")
				return MakeTextResult("Unknown render capability property: " + it.key(), true);
		const bool hasCandidate = args.contains("preset");
		const QString candidate = args["preset"].toString();
		if (hasCandidate && (!args["preset"].isString() || !candidate.endsWith(".mirender", Qt::CaseInsensitive) ||
			candidate.contains('/') || candidate.contains('\\') || candidate.size() > 256))
			return MakeTextResult("preset must be a .mirender filename.", true);

		auto* app = global::_app;
		auto findPreset = [&](const VarType& key) -> obj_render_preset* {
			if (!ds_map_valid(global::render_preset_map))
				return nullptr;
			const VarType id = DsMap(global::render_preset_map).Value(key);
			return !is_undefined(id) && id != null_ ? ObjTypeOpt(obj_render_preset, id.ToInt()) : nullptr;
		};
		auto describe = [](const VarType& key, obj_render_preset* preset, IntType renderer) {
			QJsonObject out{{"preset", key.ToStr().QStr()}, {"loaded", preset != nullptr}};
			if (!preset)
				return out;
			const bool realistic = renderer == e_renderer_REALISTIC;
			const bool supported = realistic ? bool(preset->has_realistic) : bool(preset->has_standard);
			out["supports_renderer"] = supported;
			out["name"] = preset->name.ToStr().QStr();
			out["locked"] = bool(preset->locked);
			out["sections"] = QJsonObject{{"special_effects", bool(preset->has_fx)},
				{"graphics", bool(preset->has_graphics)}, {"materials", bool(preset->has_materials)}};
			auto* r = supported ? ObjTypeOpt(obj_render_preset_renderer, preset->renderer.Value(renderer).ToInt()) : nullptr;
			if (!r)
				return out;
			QJsonObject settings{{"ssao", bool(r->ssao)}, {"ssao_blur_passes", r->ssao_blur_passes},
				{"shadows", bool(r->shadows)}, {"shadows_blur_quality", r->shadows_blur_quality.ToReal()},
				{"shadows_sun_cascades", r->shadows_sun_cascades}, {"shadows_sun_buffer_size", r->shadows_sun_buffer_size.ToReal()},
				{"shadows_spot_buffer_size", r->shadows_spot_buffer_size.ToReal()}, {"shadows_point_buffer_size", r->shadows_point_buffer_size.ToReal()},
				{"glow", bool(r->glow)}, {"aa", bool(r->aa)}, {"aa_power", r->aa_power.ToReal()}, {"dof_quality", r->dof_quality}};
			if (realistic)
			{
				settings["samples"] = r->samples.ToReal();
				settings["aa_mode"] = r->aa_mode.ToReal();
				settings["jittered_shadows"] = bool(r->shadows_jittered);
				settings["transparent_shadows"] = bool(r->shadows_transparent);
				settings["subsurface_samples"] = r->subsurface_samples.ToReal();
				settings["indirect"] = bool(r->indirect);
				settings["indirect_precision"] = r->indirect_precision.ToReal();
				settings["indirect_resolution"] = r->indirect_resolution.ToReal();
				settings["indirect_bounces"] = r->indirect_bounces;
				settings["reflections"] = bool(r->reflections);
				settings["reflections_precision"] = r->reflections_precision.ToReal();
				settings["reflections_resolution"] = r->reflections_resolution.ToReal();
				settings["reflections_bounces"] = r->reflections_bounces;
			}
			else
			{
				settings["dof_realistic_blur"] = bool(r->dof_realistic_blur);
				settings["motion_blur_quality"] = r->motion_blur_quality;
			}
			out["stored_settings"] = settings;
			return out;
		};

		const VarType standard = app->project_render_preset.Value(e_renderer_STANDARD);
		const VarType realistic = app->project_render_preset.Value(e_renderer_REALISTIC);
		const QJsonObject width{{"minimum", RenderMinSide}, {"maximum", RenderMaxWidth}};
		const QJsonObject height{{"minimum", RenderMinSide}, {"maximum", RenderMaxHeight}};
		const QJsonObject fps{{"minimum", 1}, {"maximum", RenderMaxFps}, {"default", 30}};
		const QJsonObject samples{{"minimum", 1}, {"maximum", RenderMaxSamples}, {"renderer", "realistic"}};
		const QJsonArray formats{"mp4", "mov", "wmv"};
		QJsonObject operations{
			{"render_camera_frame", QJsonObject{{"width", width}, {"height", height}, {"dimension_policy", "clamp"},
				{"default_width", 960}, {"default_height", 540}, {"frame_default", "timeline_marker"}, {"samples", samples},
				{"async", false}, {"transparent_background", true}, {"profile", true}, {"output", "inline_png_or_optional_file"}}},
			{"export_video", QJsonObject{{"dimension_policy", "project_default_then_round_up_even"},
				{"invalid_dimension_fallback", QJsonArray{1280,720}}, {"fps", QJsonObject{{"minimum", 1}, {"maximum", std::numeric_limits<int>::max()}, {"default", 30}}},
				{"samples", samples}, {"documented_formats", formats}, {"async", true}, {"audio", true}, {"watermark", true},
				{"range_default", "zero_to_timeline_length"}, {"reversed_range_policy", "legacy_three_second_fallback"},
				{"camera_required", false}, {"transparent_background", false}}},
			{"export_image_sequence", QJsonObject{{"width", width}, {"height", height}, {"dimension_policy", "reject_outside_range"}, {"dimension_default", "project"},
				{"fps", fps}, {"samples", samples}, {"png_compression", QJsonObject{{"minimum", 0}, {"maximum", RenderMaxPngCompression}, {"lossless", true}, {"default_policy", "encoder_default"}}},
				{"max_output_frames", RenderMaxFrames}, {"async", true},
				{"transparent_background", true}, {"watermark", true}, {"output", "numbered_pngs_in_new_directory"},
				{"range_required", true}, {"camera_required", true}}},
			{"render_queue_add", QJsonObject{{"width", width}, {"height", height}, {"dimension_policy", "reject_outside_range_then_round_up_even"}, {"dimension_default", "project"},
				{"fps", fps}, {"samples", samples}, {"max_output_frames", RenderMaxFrames}, {"max_jobs", RenderQueueMaxJobs},
				{"bitrate", QJsonObject{{"minimum", 1}, {"maximum", RenderMaxBitrate}, {"default", 4000000}}},
				{"documented_formats", formats}, {"saved_project_required", true}, {"camera_required", true},
				{"audio", true}, {"watermark", true}, {"transparent_background", false}}}
		};
		QJsonObject out{{"renderers", QJsonArray{"quick","standard","realistic"}}, {"quick_shading", bool(app->setting_quick_mode_shading > IntType(0))},
			{"project_width", app->project_video_width.ToReal()}, {"project_height", app->project_video_height.ToReal()},
			{"selected_presets", QJsonObject{{"standard", describe(standard, findPreset(standard), e_renderer_STANDARD)},
				{"realistic", describe(realistic, findPreset(realistic), e_renderer_REALISTIC)}}},
			{"operations", operations}};
		if (hasCandidate)
		{
			const StringType key(candidate);
			auto* preset = findPreset(key);
			if (!preset)
				return MakeTextResult("Render preset not loaded: " + candidate, true);
			out["candidate_preset"] = QJsonObject{{"standard", describe(key, preset, e_renderer_STANDARD)},
				{"realistic", describe(key, preset, e_renderer_REALISTIC)}};
		}
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetRenderSettings(const QJsonObject& args)
	{
		QString presetName;
		IntType presetRenderer = e_renderer_STANDARD;
		IntType previousPreset = null_;
		if (args.contains("renderer") && !args.contains("preset"))
			return MakeTextResult("renderer applies only when loading a preset.", true);
		if (args.contains("preset"))
		{
			if (!args["preset"].isString())
				return MakeTextResult("preset must be a .mirender filename.", true);
			presetName = args["preset"].toString();
			if (!presetName.endsWith(".mirender", Qt::CaseInsensitive) || presetName.contains('/') || presetName.contains('\\'))
				return MakeTextResult("preset must be a .mirender filename.", true);
			if (args.contains("renderer"))
			{
				const QString renderer = args["renderer"].toString().toLower();
				if (!args["renderer"].isString() || (renderer != "standard" && renderer != "realistic"))
					return MakeTextResult("renderer must be standard or realistic.", true);
				presetRenderer = renderer == "realistic" ? e_renderer_REALISTIC : e_renderer_STANDARD;
			}
			else
			{
				const IntType current = global::renderer_edit.ToInt();
				if (current == e_renderer_STANDARD || current == e_renderer_REALISTIC)
					presetRenderer = current;
			}
			const VarType presetId = DsMap(global::render_preset_map).Value(StringType(presetName));
			obj_render_preset* preset = !is_undefined(presetId) && presetId != null_ ?
				ObjTypeOpt(obj_render_preset, presetId.ToInt()) : nullptr;
			if (!preset)
				return MakeTextResult("Render preset not loaded: " + presetName, true);
			if ((presetRenderer == e_renderer_STANDARD && !preset->has_standard) ||
				(presetRenderer == e_renderer_REALISTIC && !preset->has_realistic))
				return MakeTextResult("Render preset does not support the selected renderer.", true);
			const VarType currentPreset = DsMap(global::render_preset_map).Value(global::_app->project_render_preset.Value(presetRenderer));
			if (is_undefined(currentPreset) || currentPreset == null_ || !ObjTypeOpt(obj_render_preset, currentPreset.ToInt()))
				return MakeTextResult("Current render preset is not loaded.", true);
			previousPreset = currentPreset.ToInt();
		}
		if (args.contains("samples")) global::_app->project_render_samples = std::max(1.0, args["samples"].toDouble());
		if (args.contains("shadows")) global::_app->project_render_shadows = BoolType(args["shadows"].toBool());
		if (args.contains("planar_mirrors")) global::_app->project_render_planar_mirrors = BoolType(args["planar_mirrors"].toBool());
		if (args.contains("smoke_simulation")) global::_app->project_render_smoke_simulation = BoolType(args["smoke_simulation"].toBool());
		if (previousPreset != null_)
		{
			QScopedValueRollback<VarType> rendererEdit(global::renderer_edit, VarType(presetRenderer));
			QScopedValueRollback<IntType> presetEdit(global::render_preset_edit, previousPreset);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			action_project_render_preset(ScopeAny(global::_app->id), StringType(presetName));
			global::_app->project_changed = true;
			view_changed();
		}
		return ToolGetAppState();
	}

	QJsonObject McpServer::ToolGetShaderGraph(const QJsonObject& args)
	{
		obj_timeline* timeline = FindTimelineByArg(args);
		if (!timeline)
			return MakeTextResult("Timeline not found.", true);
		QJsonObject out = MaterialGraph::Describe(timeline);
		out["save_id"] = timeline->save_id.ToStr().QStr();
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolExportShaderGraph(const QJsonObject& args)
	{
		if (args.size() != 2 || !args["save_id"].isString() || args["save_id"].toString().isEmpty() ||
			!args["output_path"].isString() || args["output_path"].toString().isEmpty())
			return MakeTextResult("Expected save_id and output_path.", true);
		auto* timeline = FindTimelineByArg(args);
		if (!MaterialGraph::Supports(timeline))
			return MakeTextResult("Shader graph requires a shape timeline.", true);
		QString path, error;
		if (!MaterialGraph::WriteGraphFile(args["output_path"].toString(), timeline->materialGraph, path, error))
			return MakeTextResult(error, true);
		const QJsonObject graph = MaterialGraph::GraphJson(*timeline->materialGraph->compiled);
		return MakeJsonResult(QJsonObject{{"saved", true}, {"path", path}, {"save_id", timeline->save_id.ToStr().QStr()},
			{"version", graph["version"]}, {"node_count", graph["nodes"].toArray().size()}});
	}

	QJsonObject McpServer::ToolImportShaderGraph(const QJsonObject& args)
	{
		if (args.size() != 2 || !args["save_id"].isString() || args["save_id"].toString().isEmpty() ||
			!args["path"].isString() || args["path"].toString().isEmpty())
			return MakeTextResult("Expected save_id and path.", true);
		auto* timeline = FindTimelineByArg(args);
		if (!MaterialGraph::Supports(timeline))
			return MakeTextResult("Shader graph requires a shape timeline.", true);
		QString error;
		auto document = MaterialGraph::ReadGraphFile(args["path"].toString(), error);
		if (!document)
			return MakeTextResult(error, true);
		const bool changed = !timeline->materialGraph || timeline->materialGraph->serialized != document->serialized;
		if (!MaterialGraph::SetDocument(timeline, std::move(document)))
			return MakeTextResult("Could not apply graph file.", true);
		QJsonObject out = MaterialGraph::Describe(timeline);
		out["save_id"] = timeline->save_id.ToStr().QStr();
		out["changed"] = changed;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolDuplicateShaderGraphNodes(const QJsonObject& args)
	{
		if (args.size() != 2 || !args["save_id"].isString() || args["save_id"].toString().isEmpty() ||
			!args["node_ids"].isArray())
			return MakeTextResult("Expected save_id and node_ids.", true);
		auto* timeline = FindTimelineByArg(args);
		if (!MaterialGraph::Supports(timeline) || !timeline->materialGraph || !timeline->materialGraph->compiled)
			return MakeTextResult("A valid existing shape material graph is required.", true);
		const auto ids = args["node_ids"].toArray();
		if (ids.isEmpty() || ids.size() > int(MaterialGraph::MaxNodes))
			return MakeTextResult("Expected 1 to 128 node ids.", true);
		std::vector<MaterialGraph::NodeId> selected;
		selected.reserve(ids.size());
		for (const auto& value : ids)
		{
			MaterialGraph::NodeId id;
			if (!MaterialGraph::ReadId(value, id))
				return MakeTextResult("Expected positive integer node ids.", true);
			selected.push_back(id);
		}
		const auto& current = *timeline->materialGraph->compiled;
		const auto mask = current.checker ? current.checker->mask : 0;
		const auto cells = current.checker ? current.checker->cells : 0;
		const auto gradient = current.gradient ? current.gradient->node : 0;
		const auto axis = current.gradient ? current.gradient->axis : MaterialGraph::GradientAxis::U;
		const auto steps = current.gradient ? current.gradient->steps : 0;
		const auto pattern = current.gradient ? current.gradient->pattern : MaterialGraph::GradientPattern::Ramp;
		auto graph = current.graph;
		const auto duplicated = MaterialGraph::DuplicateNodes(graph, std::move(selected), mask ? mask : gradient);
		if (!duplicated)
			return MakeTextResult(QString::fromLatin1(MaterialGraph::DuplicateMessage(duplicated.error)), true);
		MaterialGraph::Compiled compiled;
		QString error;
		if (!MaterialGraph::CompileDocumentGraph(std::move(graph), mask, cells, compiled, error, gradient, axis, steps, pattern))
			return MakeTextResult(error, true);
		auto document = MaterialGraph::MakeDocument(std::move(compiled));
		if (!MaterialGraph::SetDocument(timeline, std::move(document)))
			return MakeTextResult("Could not duplicate graph nodes.", true);
		QJsonObject out = MaterialGraph::Describe(timeline);
		out["save_id"] = timeline->save_id.ToStr().QStr();
		QJsonArray mapping;
		for (const auto& pair : duplicated.ids)
			mapping.append(QJsonObject{{"from", double(pair.first)}, {"to", double(pair.second)}});
		out["duplicated"] = mapping;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetShaderGraph(const QJsonObject& args)
	{
		obj_timeline* timeline = FindTimelineByArg(args);
		if (!MaterialGraph::Supports(timeline))
			return MakeTextResult("Shader graph requires a shape timeline.", true);
		if (!args.contains("graph"))
			return MakeTextResult("graph is required; use null to clear.", true);
		std::shared_ptr<const MaterialGraph::Document> document;
		const QJsonValue graph = args["graph"];
		if (!graph.isNull())
		{
			MaterialGraph::Compiled compiled;
			QString error;
			if (!MaterialGraph::ReadGraph(graph, compiled, error))
				return MakeTextResult(error, true);
			document = MaterialGraph::MakeDocument(std::move(compiled));
		}
		if (!MaterialGraph::SetDocument(timeline, std::move(document)))
			return MakeTextResult("Could not set shader graph.", true);
		return ToolGetShaderGraph(args);
	}

	QJsonObject McpServer::ToolProjectAction(const QJsonObject& args)
	{
		QString act = args["action"].toString().toLower();
		if (act == "new")
		{
			if (args.contains("name") && !args["name"].isString())
				return MakeTextResult("Project name must be a string.", true);
			if (args.contains("folder") && !args["folder"].isString())
				return MakeTextResult("Project folder must be a string.", true);
			QString name = args["name"].toString();
			bool hasFolder = args.contains("folder");
			QString folder = args["folder"].toString();
			QString path;
			if (hasFolder)
			{
				QString pname = name.isEmpty() ? QString("New Project") : name;
				QString filename = filename_get_valid(StringType(pname)).ToStr().QStr();
				if (filename.isEmpty() || filename == "." || filename == ".." || QFileInfo(filename).fileName() != filename)
					return MakeTextResult("Invalid project name.", true);
				QDir directory(folder);
				path = directory.filePath(filename + ".miproject");
				QFileInfo target(path);
				if (target.exists() || target.isSymLink())
					return MakeTextResult("Project file already exists: " + path + ". Use open to work on it.", true);
				if ((!directory.exists() && !QDir().mkpath(folder)) || !QDir(folder).exists())
					return MakeTextResult("Could not create project folder: " + folder, true);
			}

			popup_close(ScopeAny(global::_app->id));
			project_reset(ScopeAny(global::_app->id));
			if (args.contains("name") && args["name"].isString())
				global::_app->project_name = StringType(name);
			if (hasFolder)
			{
				global::_app->project_folder = StringType(folder);
				global::_app->project_file = StringType(path);
			}
			return ToolGetAppState();
		}
		if (act == "save")
		{
			QString activePath = global::_app->project_file.ToStr().QStr();
			QString path = args["path"].toString();
			if (path.isEmpty())
				path = activePath;
			if (path.isEmpty())
				return MakeTextResult("No project file path. Provide path to save.", true);

			auto pathKey = [](const QString& value)
			{
				QFileInfo info(value);
				QString canonical = info.canonicalFilePath();
				if (!canonical.isEmpty())
					return canonical;
				QString parent = info.absoluteDir().canonicalPath();
				return parent.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : QDir(parent).filePath(info.fileName());
			};
			bool activeSave = activePath.isEmpty() || QFileInfo(activePath) == QFileInfo(path) ||
#if OS_WINDOWS
				pathKey(activePath).compare(pathKey(path), Qt::CaseInsensitive) == 0;
#else
				pathKey(activePath) == pathKey(path);
#endif
			QString sourceFolder = global::_app->project_folder.QStr();
			QDir destination = QFileInfo(path).absoluteDir();
			if (!activeSave && !sourceFolder.isEmpty() && destination.exists())
			{
				QDir source(sourceFolder);
				bool sameFolder = QFileInfo(source.absolutePath()) == QFileInfo(destination.absolutePath()) ||
#if OS_WINDOWS
					pathKey(source.absolutePath()).compare(pathKey(destination.absolutePath()), Qt::CaseInsensitive) == 0;
#else
					pathKey(source.absolutePath()) == pathKey(destination.absolutePath());
#endif
				if (!sameFolder)
				{
					for (IntType id : project_save_resource_ids(ScopeAny(global::_app->id)))
					{
						auto* resource = ObjTypeOpt(obj_resource, id);
						if (!resource)
							continue;
						QString filename = resource->filename.ToStr().QStr();
						if (filename.isEmpty() || QFileInfo(filename).fileName() != filename)
							continue;
						QString src = source.filePath(filename), dst = destination.filePath(filename);
						bool sourceExists = false, destinationExists = false;
						switch (resource->type.ToInt())
						{
							case e_res_type_SCHEMATIC:
							case e_res_type_FROM_WORLD:
								sourceExists = QFileInfo(src).isFile() || QFileInfo(src + ".meshcache").isFile();
								destinationExists = QFileInfo(dst).isFile() || QFileInfo(dst + ".meshcache").isFile();
								break;
							case e_res_type_SKIN:
							case e_res_type_DOWNLOADED_SKIN:
							case e_res_type_ITEM_SHEET:
							case e_res_type_LEGACY_BLOCK_SHEET:
							case e_res_type_BLOCK_SHEET:
							case e_res_type_PARTICLE_SHEET:
							case e_res_type_TEXTURE:
							case e_res_type_FONT:
							case e_res_type_SOUND:
							case e_res_type_MODEL:
								sourceExists = QFileInfo(src).isFile();
								destinationExists = QFileInfo(dst).isFile();
								break;
						}
						if (sourceExists && !destinationExists)
							return MakeTextResult("Destination is missing project resource: " + filename + ". Use save_as to copy project resources.", true);
						if (resource->type == e_res_type_MODEL && resource->model_format == e_model_format_BLOCK &&
							resource->model_texture_map != null_)
						{
							const QString stem = QFileInfo(filename).completeBaseName();
							IntType map = resource->model_texture_map;
							for (VarType key = ds_map_find_first(map); !is_undefined(key); key = ds_map_find_next(map, key))
							{
								const QString sidecar = stem + "/" + key.ToStr().QStr() + ".png";
								QFile original(source.filePath(sidecar)), copy(destination.filePath(sidecar));
								bool same = original.open(QIODevice::ReadOnly) && copy.open(QIODevice::ReadOnly) &&
									original.size() == copy.size();
								while (same && !original.atEnd())
								{
									const QByteArray a = original.read(65536), b = copy.read(65536);
									same = !a.isEmpty() && a == b;
								}
								if (!same)
									return MakeTextResult("Destination requires matching model texture: " + sidecar, true);
							}
						}
					}
				}
			}
			auto changed = global::_app->project_changed;
			auto recent = global::_app->recent_add_wait;
			BoolType saved = project_save(ScopeAny(global::_app->id), StringType(path));
			if (!activeSave)
			{
				global::_app->project_changed = changed;
				global::_app->recent_add_wait = recent;
			}
			QJsonObject out;
			out["saved"] = bool(saved);
			out["path"] = path;
			return MakeJsonResult(out, !saved);
		}
		if (act == "save_as")
		{
			QString folder = args["folder"].toString();
			if (folder.trimmed().isEmpty())
				return MakeTextResult("A new destination folder is required.", true);
			QFileInfo target(QDir::cleanPath(QFileInfo(folder).absoluteFilePath()));
			if (target.exists() || target.isSymLink() || target.fileName().isEmpty())
				return MakeTextResult("Save As requires a new destination folder.", true);

			QString name = args["name"].toString(global::_app->project_name.ToStr().QStr());
			if (name.trimmed().isEmpty())
				return MakeTextResult("A project name is required.", true);
			QString validName = filename_get_valid(StringType(name)).ToStr().QStr();
			if (validName.isEmpty() || validName == "." || validName == ".." || QFileInfo(validName).fileName() != validName)
				return MakeTextResult("Invalid project name.", true);

			QDir source(global::_app->project_folder.QStr());
			QSet<QString> destinations;
			destinations.insert((validName + ".miproject").toCaseFolded());
			for (IntType id : project_save_resource_ids(ScopeAny(global::_app->id)))
			{
				auto* resource = ObjTypeOpt(obj_resource, id);
				if (!resource)
					return MakeTextResult("Save As could not resolve a project resource.", true);
				switch (resource->type.ToInt())
				{
					case e_res_type_SCHEMATIC:
					case e_res_type_FROM_WORLD:
					case e_res_type_SKIN:
					case e_res_type_DOWNLOADED_SKIN:
					case e_res_type_ITEM_SHEET:
					case e_res_type_LEGACY_BLOCK_SHEET:
					case e_res_type_BLOCK_SHEET:
					case e_res_type_PARTICLE_SHEET:
					case e_res_type_TEXTURE:
					case e_res_type_FONT:
					case e_res_type_SOUND:
					case e_res_type_PACK:
						break;
					default:
						return MakeTextResult("Save As does not support resource type " + QString::number(qint64(resource->type.ToInt())) + ": " + resource->filename.ToStr().QStr(), true);
				}
				QString filename = resource->filename.ToStr().QStr();
				if (filename.isEmpty() || filename == "." || filename == ".." || filename.contains('/') || filename.contains('\\') || QFileInfo(filename).fileName() != filename)
					return MakeTextResult("Save As requires a local resource filename: " + filename, true);

				QString path = source.filePath(filename);
				if (resource->type == e_res_type_PACK)
					path = project_save_pack_source(StringType(path), resource->filename.ToStr()).QStr();
				QFileInfo sourceFile(path), cacheFile(path + ".meshcache");
				bool scenery = resource->type == e_res_type_SCHEMATIC || resource->type == e_res_type_FROM_WORLD;
				if ((!sourceFile.isFile() && !(scenery && cacheFile.isFile())) ||
					(sourceFile.exists() && !sourceFile.isFile()) ||
					(scenery && cacheFile.exists() && !cacheFile.isFile()))
					return MakeTextResult("Save As requires a local resource file or scenery cache: " + filename, true);
				QString key = filename.toCaseFolded();
				if (destinations.contains(key))
					return MakeTextResult("Save As resource filename collision: " + filename, true);
				destinations.insert(key);
				if (scenery && cacheFile.isFile())
				{
					QString cacheName = filename + ".meshcache";
					QString key = cacheName.toCaseFolded();
					if (destinations.contains(key))
						return MakeTextResult("Save As resource filename collision: " + cacheName, true);
					destinations.insert(key);
				}
			}

			QDir parent = target.absoluteDir();
			if (!parent.mkdir(target.fileName()))
				return MakeTextResult("Could not create new destination folder.", true);
			if (!project_save_as_to(ScopeAny(global::_app->id), StringType(target.absoluteFilePath()), StringType(name),
				global::_app->project_author, global::_app->project_description, true))
				return MakeTextResult("Save As failed; the original project is still active.", true);

			QJsonObject out;
			out["saved"] = true;
			out["path"] = global::_app->project_file.ToStr().QStr();
			return MakeJsonResult(out);
		}
		if (act == "open")
		{
			QString path = args["path"].toString();
			if (path.isEmpty() || !QFileInfo::exists(path))
				return MakeTextResult("Project file does not exist: " + path, true);
			BoolType ok = project_load(ScopeAny(global::_app->id), StringType(path), true);
			QJsonObject out;
			out["loaded"] = bool(ok);
			out["path"] = path;
			if (!ok)
				out["error"] = "Project could not be loaded or its format is unsupported.";
			return MakeJsonResult(out, !ok);
		}
		if (act == "list_presets")
		{
			QDir dir(QString(gmlGlobal::working_directory.QStr()) + "/Data/Render");
			QJsonArray presets;
			for (const QString& f : dir.entryList({"*.mirender"}, QDir::Files, QDir::Name))
				presets.append(f);
			QJsonObject out;
			out["presets"] = presets;
			return MakeJsonResult(out);
		}
		return MakeTextResult("Unknown project action: " + act, true);
	}

	QJsonObject McpServer::ToolCaptureViewport(const QJsonObject& args)
	{
		if (!App || !App->mainWindow)
			return MakeTextResult("No active window to capture.", true);

		QPixmap pix = App->mainWindow->grab();
		QImage img = pix.toImage();
		if (img.isNull())
			return MakeTextResult("Failed to capture viewport image.", true);

		QString savePath = args["save_path"].toString();
		if (!savePath.isEmpty() && !img.save(savePath, "PNG"))
			return MakeTextResult("Failed to save screenshot: " + savePath, true);

		QByteArray pngBytes;
		QBuffer qbuf(&pngBytes);
		qbuf.open(QIODevice::WriteOnly);
		if (!img.save(&qbuf, "PNG"))
			return MakeTextResult("Failed to encode screenshot.", true);

		QJsonObject imgItem;
		imgItem["type"] = "image";
		imgItem["mimeType"] = "image/png";
		imgItem["data"] = QString::fromLatin1(pngBytes.toBase64());

		QJsonObject meta;
		meta["width"] = img.width();
		meta["height"] = img.height();
		if (!savePath.isEmpty())
			meta["saved_path"] = savePath;
		QJsonObject textItem;
		textItem["type"] = "text";
		textItem["text"] = QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact));

		QJsonArray content;
		content.append(imgItem);
		content.append(textItem);
		QJsonObject res;
		res["content"] = content;
		return res;
	}


	namespace
	{
		QString RenderQueuePathKey(const QString& path)
		{
#if OS_WINDOWS
			return path.toCaseFolded();
#else
			return path;
#endif
		}

		bool RenderQueueEditorIdle()
		{
			return global::_app && IsAssetsReady() && !load_active() && global::_app->window_state.QStr() == "" &&
				global::_app->popup_current == null_ && !bool(global::_app->window_place) &&
				!global::_app->place_build && !global::_app->place_selection;
		}

		bool RenderQueueFileSnapshot(const QString& input, QString& path, QByteArray& digest)
		{
			QFileInfo info(input);
			path = info.canonicalFilePath();
			if (path.isEmpty() || !info.isFile() || info.suffix().compare("miproject", Qt::CaseInsensitive) != 0)
				return false;
			QFile file(path);
			QCryptographicHash hash(QCryptographicHash::Sha256);
			if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
				return false;
			digest = hash.result();
			return true;
		}

		bool RenderQueueProjectSnapshot(QString& path, QByteArray& digest)
		{
			return global::_app && !global::_app->project_changed && !load_active() &&
				RenderQueueFileSnapshot(global::_app->project_file.ToStr().QStr(), path, digest);
		}

		bool RenderQueueOutputPath(const QString& input, QString& output)
		{
			if (input.trimmed().isEmpty())
				return false;
			QFileInfo info(input);
			QString parent = info.absoluteDir().canonicalPath();
			const QString suffix = info.suffix().toLower();
			if (parent.isEmpty() || info.fileName().isEmpty() ||
				(suffix != "mp4" && suffix != "mov" && suffix != "wmv"))
				return false;
			output = QDir(parent).filePath(info.fileName());
			QFileInfo target(output);
			return !target.exists() && !target.isSymLink();
		}
	}


	namespace
	{
		bool QueueManifestPath(const QString& path, bool project)
		{
			if (path.isEmpty() || !QFileInfo(path).isAbsolute() || QDir::cleanPath(path) != path)
				return false;
			const QString suffix = QFileInfo(path).suffix().toLower();
			return project ? suffix == "miproject" : suffix == "mp4" || suffix == "mov" || suffix == "wmv";
		}

		bool QueueManifestTemporary(const QString& path, const QString& output)
		{
			if (path.isEmpty())
				return true;
			if (!QueueManifestPath(path, false))
				return false;
			QFileInfo file(path), target(output);
			const QString prefix = ".mineimator-render-";
			const QString base = file.completeBaseName();
			if (file.absolutePath() != target.absolutePath() || file.suffix().toLower() != target.suffix().toLower() ||
				!base.startsWith(prefix) || base.size() != prefix.size() + 6)
				return false;
			for (QChar ch : base.mid(prefix.size()))
				if (!ch.isLetterOrNumber())
					return false;
			return true;
		}

		bool ParseExportSamples(const QJsonObject& options, const QString& renderer, int& samples)
		{
			samples = 0;
			if (!options.contains("samples"))
				return true;
			const QJsonValue raw = options["samples"];
			const double count = raw.toDouble();
			if (renderer != "realistic" || !raw.isDouble() || !std::isfinite(count) ||
				count != std::floor(count) || count < 1 || count > RenderMaxSamples)
				return false;
			samples = int(count);
			return true;
		}

		bool QueueManifestOptions(const QJsonObject& options, const QString& output)
		{
			if (options.size() != (options.contains("samples") ? 12 : 11) || !options["output_path"].isString() || options["output_path"].toString() != output ||
				!options["camera_save_id"].isString() || options["camera_save_id"].toString().isEmpty() ||
				options["camera_save_id"].toString().size() > 256 || !options["renderer"].isString() ||
				!options["include_audio"].isBool() || !options["watermark"].isBool())
				return false;
			const QString renderer = options["renderer"].toString();
			if (renderer != "quick" && renderer != "standard" && renderer != "realistic")
				return false;
			int samples;
			if (!ParseExportSamples(options, renderer, samples))
				return false;
			auto integer = [&](const char* name, double low, double high)
			{
				const QJsonValue raw = options[name];
				const double value = raw.toDouble();
				return raw.isDouble() && std::isfinite(value) && value == std::floor(value) && value >= low && value <= high;
			};
			if (!integer("width", RenderMinSide, RenderMaxWidth) || !integer("height", RenderMinSide, RenderMaxHeight) ||
				options["width"].toInt() % 2 || options["height"].toInt() % 2 ||
				!integer("fps", 1, RenderMaxFps) || !integer("bitrate", 1, RenderMaxBitrate) ||
				!options["start_frame"].isDouble() || !options["end_frame"].isDouble())
				return false;
			const double start = options["start_frame"].toDouble();
			const double end = options["end_frame"].toDouble();
			return std::isfinite(start) && std::isfinite(end) && start >= 0 && end > start;
		}

		bool QueueManifestNumber(const QJsonValue& value, qulonglong& result)
		{
			if (!value.isString())
				return false;
			bool ok = false;
			result = value.toString().toULongLong(&ok);
			return ok && QString::number(result) == value.toString();
		}
	}

	void McpServer::InitializeRenderQueuePersistence()
	{
		auto block = [&](const QString& error)
		{
			renderQueuePersistenceBlocked = true;
			renderQueuePersistenceError = error;
			renderQueueRunning = false;
		};
		const QString configured = qEnvironmentVariable("MINEIMATOR_RENDER_QUEUE_MANIFEST");
		const QString requested = configured.isEmpty() ?
			QDir(user_directory_get().QStr()).filePath("render-queue.json") : configured;
		QFileInfo info(requested);
		if (!info.isAbsolute() || info.fileName().isEmpty() || info.isSymLink() ||
			!QDir().mkpath(info.absolutePath()))
		{
			block("render queue manifest path is unavailable");
			return;
		}
		const QString parent = info.absoluteDir().canonicalPath();
		if (parent.isEmpty())
		{
			block("render queue manifest directory is unavailable");
			return;
		}
		renderQueueManifestPath = QDir(parent).filePath(info.fileName());
		renderQueueManifestLock = std::make_unique<QLockFile>(renderQueueManifestPath + ".lock");
		if (!renderQueueManifestLock->tryLock(0))
		{
			block("render queue manifest is locked by another editor");
			return;
		}
		QFileInfo manifest(renderQueueManifestPath);
		if (manifest.isSymLink())
		{
			block("render queue manifest must not be a symbolic link");
			return;
		}
		if (!manifest.exists())
			return;
		QFile file(renderQueueManifestPath);
		if (!manifest.isFile() || !file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024)
		{
			block("render queue manifest could not be read");
			return;
		}
		QJsonParseError parseError;
		const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
		file.close();
		const QJsonObject root = doc.object();
		qulonglong next = 0;
		const QJsonArray jobs = root["jobs"].toArray();
		if (parseError.error != QJsonParseError::NoError || !doc.isObject() ||
			root["version"].toInt(-1) != 1 || !QueueManifestNumber(root["next_id"], next) ||
			!root["jobs"].isArray() || jobs.size() > RenderQueueMaxJobs)
		{
			block("invalid render queue manifest; original file retained");
			return;
		}
		QVector<RenderQueueEntry> restored;
		QSet<QString> ids, outputs;
		bool interrupted = false;
		for (const QJsonValue& value : jobs)
		{
			const QJsonObject job = value.toObject();
			RenderQueueEntry entry;
			entry.id = job["id"].toString();
			entry.projectPath = job["project_path"].toString();
			entry.outputPath = job["output_path"].toString();
			entry.temporaryPath = job["temporary_path"].toString();
			entry.error = job["error"].toString();
			const QByteArray digestHex = job["project_digest"].toString().toLatin1();
			entry.projectDigest = QByteArray::fromHex(digestHex);
			entry.options = job["options"].toObject();
			entry.attempts = job["attempts"].toInt(-1);
			qulonglong number = 0;
			const QJsonArray retained = job["retained_temporary_paths"].toArray();
			if (!value.isObject() || !QueueManifestNumber(job["id"], number) || !number || number > next ||
				ids.contains(entry.id) || outputs.contains(RenderQueuePathKey(entry.outputPath)) ||
				!QueueManifestPath(entry.projectPath, true) || !QueueManifestPath(entry.outputPath, false) ||
				entry.projectDigest.size() != 32 || entry.projectDigest.toHex() != digestHex ||
				!job["options"].isObject() || !QueueManifestOptions(entry.options, entry.outputPath) ||
				!job["temporary_path"].isString() || !QueueManifestTemporary(entry.temporaryPath, entry.outputPath) ||
				!job["error"].isString() || entry.attempts < 0 ||
				!QueueManifestNumber(job["frames"], entry.frames) || !QueueManifestNumber(job["total"], entry.total) ||
				!entry.total || entry.total > RenderMaxFrames || entry.frames > entry.total ||
				!job["retained_temporary_paths"].isArray() || retained.size() > 64)
			{
				block("invalid render queue job; original manifest retained");
				return;
			}
			for (const QJsonValue& path : retained)
			{
				const QString temporary = path.toString();
				if (!path.isString() || temporary.isEmpty() || temporary == entry.temporaryPath ||
					!QueueManifestTemporary(temporary, entry.outputPath) || entry.retainedTemporaryPaths.contains(temporary))
				{
					block("invalid retained render queue output; original manifest retained");
					return;
				}
				entry.retainedTemporaryPaths.append(temporary);
			}
			const QString state = job["state"].toString();
			if (state == "pending" && entry.frames == 0 && entry.temporaryPath.isEmpty())
				entry.phase = RenderQueueEntry::Phase::Pending;
			else if (state == "succeeded" && entry.frames == entry.total && entry.attempts > 0 && entry.temporaryPath.isEmpty())
				entry.phase = RenderQueueEntry::Phase::Succeeded;
			else if (state == "failed")
				entry.phase = RenderQueueEntry::Phase::Failed;
			else if (state == "cancelled")
				entry.phase = RenderQueueEntry::Phase::Cancelled;
			else if (state == "running" && entry.attempts > 0 && !entry.temporaryPath.isEmpty())
			{
				entry.phase = RenderQueueEntry::Phase::Failed;
				entry.error = "interrupted by editor exit; retry restarts from frame zero";
				if (QFileInfo::exists(entry.outputPath) || QFileInfo(entry.outputPath).isSymLink())
					entry.error += "; destination exists and will not be overwritten";
				interrupted = true;
			}
			else
			{
				block("invalid render queue job state; original manifest retained");
				return;
			}
			ids.insert(entry.id);
			outputs.insert(RenderQueuePathKey(entry.outputPath));
			restored.append(entry);
		}
		renderQueue = std::move(restored);
		renderQueueNextId = next;
		if (!renderQueue.isEmpty())
			renderQueuePauseReason = "restored queue; open the next saved project and resume explicitly";
		if (interrupted)
			PersistRenderQueue();
	}

	bool McpServer::PersistRenderQueue()
	{
		if (renderQueuePersistenceBlocked || !renderQueueManifestLock || !renderQueueManifestLock->isLocked())
			return false;
		if (QFileInfo(renderQueueManifestPath).isSymLink())
		{
			renderQueuePersistenceError = "render queue manifest became a symbolic link";
			return false;
		}
		QJsonArray jobs;
		for (const RenderQueueEntry& entry : renderQueue)
		{
			const char* state = "pending";
			switch (entry.phase)
			{
				case RenderQueueEntry::Phase::Pending: break;
				case RenderQueueEntry::Phase::Running: state = "running"; break;
				case RenderQueueEntry::Phase::Succeeded: state = "succeeded"; break;
				case RenderQueueEntry::Phase::Failed: state = "failed"; break;
				case RenderQueueEntry::Phase::Cancelled: state = "cancelled"; break;
			}
			QJsonArray retained;
			for (const QString& path : entry.retainedTemporaryPaths)
				retained.append(path);
			jobs.append(QJsonObject{{"id", entry.id}, {"state", state}, {"project_path", entry.projectPath},
				{"project_digest", QString::fromLatin1(entry.projectDigest.toHex())}, {"output_path", entry.outputPath},
				{"temporary_path", entry.temporaryPath}, {"retained_temporary_paths", retained}, {"error", entry.error},
				{"options", entry.options}, {"attempts", entry.attempts}, {"frames", QString::number(entry.frames)},
				{"total", QString::number(entry.total)}});
		}
		const QByteArray data = QJsonDocument(QJsonObject{{"version", 1}, {"next_id", QString::number(renderQueueNextId)},
			{"jobs", jobs}}).toJson(QJsonDocument::Compact);
		QSaveFile file(renderQueueManifestPath);
		file.setDirectWriteFallback(false);
		if (data.size() > 1024 * 1024 || !file.open(QIODevice::WriteOnly) ||
			file.write(data) != data.size() || !file.commit())
		{
			renderQueuePersistenceError = "render queue manifest could not be committed";
			return false;
		}
		renderQueuePersistenceError.clear();
		return true;
	}

	QJsonObject McpServer::RenderQueueStatus() const
	{
		QJsonArray jobs;
		bool pending = false;
		QString nextProject;
		for (const RenderQueueEntry& entry : renderQueue)
		{
			const char* state = "pending";
			switch (entry.phase)
			{
				case RenderQueueEntry::Phase::Pending:
					if (!pending)
						nextProject = entry.projectPath;
					pending = true;
					break;
				case RenderQueueEntry::Phase::Running: state = "running"; break;
				case RenderQueueEntry::Phase::Succeeded: state = "succeeded"; break;
				case RenderQueueEntry::Phase::Failed: state = "failed"; break;
				case RenderQueueEntry::Phase::Cancelled: state = "cancelled"; break;
			}
			QJsonObject job{{"job_id", entry.id}, {"state", state}, {"project_path", entry.projectPath},
				{"output_path", entry.outputPath}, {"camera_save_id", entry.options["camera_save_id"]},
				{"options", entry.options}, {"attempts", entry.attempts},
				{"frames_done", qint64(entry.frames)}, {"total_frames", qint64(entry.total)}};
			if (entry.nativeId)
				job["export_job_id"] = QString::number(entry.nativeId);
			if (!entry.temporaryPath.isEmpty())
				job["temporary_path"] = entry.temporaryPath;
			if (!entry.retainedTemporaryPaths.isEmpty())
				job["retained_temporary_paths"] = QJsonArray::fromStringList(entry.retainedTemporaryPaths);
			if (!entry.error.isEmpty())
				job["error"] = entry.error;
			if (entry.phase == RenderQueueEntry::Phase::Running && lastExport.id == entry.nativeId)
			{
				job["frames_done"] = qint64(lastExport.frames);
				job["total_frames"] = qint64(lastExport.total);
				job["cancel_requested"] = lastExport.cancelRequested;
			}
			jobs.append(job);
		}
		const char* state = renderQueueRunning ? "running" : renderQueueActive >= 0 ? "pausing" :
			pending ? "paused" : renderQueue.isEmpty() ? "idle" : "finished";
		QJsonObject result{{"state", state}, {"session_only", false}, {"jobs", jobs},
			{"editor_idle", RenderQueueEditorIdle() && !lastExport.Active()},
			{"persistent", !renderQueuePersistenceBlocked}, {"manifest_path", renderQueueManifestPath},
			{"retry_mode", "restart_job"}, {"project_switch_mode", "manual"}};
		if (pending)
			result["next_project_path"] = nextProject;
		if (!renderQueuePersistenceError.isEmpty())
			result["persistence_error"] = renderQueuePersistenceError;
		if (renderQueueActive >= 0)
			result["active_job_id"] = renderQueue[renderQueueActive].id;
		if (!renderQueuePauseReason.isEmpty())
			result["pause_reason"] = renderQueuePauseReason;
		return result;
	}

	QJsonObject McpServer::ToolRenderQueueAdd(const QJsonObject& args)
	{
		if (renderQueuePersistenceBlocked)
			return MakeTextResult(renderQueuePersistenceError, true);
		if (renderQueueRunning || renderQueueActive >= 0 || lastExport.Active() || !RenderQueueEditorIdle())
			return MakeTextResult("Pause the render queue and wait for the editor to become idle.", true);
		QString projectPath;
		QByteArray projectDigest;
		if (!RenderQueueProjectSnapshot(projectPath, projectDigest))
			return MakeTextResult("Save the current project and wait for its assets before queueing renders.", true);
		if (!args["jobs"].isArray())
			return MakeTextResult("jobs must be an array.", true);
		const QJsonArray entries = args["jobs"].toArray();
		if (entries.isEmpty() || entries.size() > RenderQueueMaxJobs - renderQueue.size())
			return MakeTextResult("The render queue accepts at most 64 jobs per session. Clear finished jobs first.", true);
		QSet<QString> outputs;
		for (const RenderQueueEntry& entry : renderQueue)
			outputs.insert(RenderQueuePathKey(entry.outputPath));
		QVector<RenderQueueEntry> accepted;
		const QSet<QString> allowed{"output_path", "camera_save_id", "width", "height", "fps", "bitrate",
			"renderer", "start_frame", "end_frame", "include_audio", "watermark", "project_path", "samples",
			"start_marker_save_id", "end_marker_save_id", "use_timeline_region"};
		for (const QJsonValue& value : entries)
		{
			if (!value.isObject())
				return MakeTextResult("Each render queue job must be an object.", true);
			const QJsonObject input = value.toObject();
			for (auto it = input.constBegin(); it != input.constEnd(); ++it)
				if (!allowed.contains(it.key()))
					return MakeTextResult("Unknown render queue job property: " + it.key(), true);
			if (input.contains("project_path") &&
				(!input["project_path"].isString() ||
				RenderQueuePathKey(QFileInfo(input["project_path"].toString()).canonicalFilePath()) != RenderQueuePathKey(projectPath)))
				return MakeTextResult("Open the requested saved project before adding its render jobs.", true);
			RenderQueueEntry entry;
			entry.projectPath = projectPath;
			entry.projectDigest = projectDigest;
			if (!input["output_path"].isString() || !RenderQueueOutputPath(input["output_path"].toString(), entry.outputPath) ||
				outputs.contains(RenderQueuePathKey(entry.outputPath)))
				return MakeTextResult("Each job requires a unique new MP4/MOV/WMV file in an existing folder.", true);
			outputs.insert(RenderQueuePathKey(entry.outputPath));
			if (!input["camera_save_id"].isString() || input["camera_save_id"].toString().isEmpty() || !FindCameraByArg(input))
				return MakeTextResult("Each job requires a valid camera_save_id in the current project.", true);
			auto integer = [&](const char* name, double fallback, double low, double high, int& out)
			{
				const QJsonValue raw = input[name];
				if (input.contains(name) && !raw.isDouble())
					return false;
				const double v = input.contains(name) ? raw.toDouble() : fallback;
				if (!std::isfinite(v) || v != std::floor(v) || v < low || v > high)
					return false;
				out = int(v);
				return true;
			};
			int width, height, fps, bitrate;
			if (!integer("width", global::_app->project_video_width.ToReal(), RenderMinSide, RenderMaxWidth, width) ||
				!integer("height", global::_app->project_video_height.ToReal(), RenderMinSide, RenderMaxHeight, height) ||
				!integer("fps", 30, 1, RenderMaxFps, fps) || !integer("bitrate", 4000000, 1, RenderMaxBitrate, bitrate))
				return MakeTextResult("Invalid queued video dimensions, fps or bitrate.", true);
			width = (width + 1) & ~1;
			height = (height + 1) & ~1;
			if ((input.contains("start_frame") && !input["start_frame"].isDouble()) ||
				(input.contains("end_frame") && !input["end_frame"].isDouble()))
				return MakeTextResult("Queued frame bounds must be numbers.", true);
			NativeCueRange range;
			const QString rangeError = ResolveNativeCueRange(input, range);
			if (!rangeError.isEmpty())
				return MakeTextResult(rangeError, true);
			const double start = range.start, end = range.end;
			entry.total = ExportJob::FrameCount(start, end, global::_app->project_tempo.ToReal(), fps);
			if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start ||
				!entry.total || entry.total > RenderMaxFrames)
				return MakeTextResult("Invalid queued frame range (maximum 100000 output frames).", true);
			if ((input.contains("renderer") && !input["renderer"].isString()) ||
				(input.contains("include_audio") && !input["include_audio"].isBool()) ||
				(input.contains("watermark") && !input["watermark"].isBool()))
				return MakeTextResult("Invalid queued renderer or boolean options.", true);
			QString renderer = input["renderer"].toString("realistic").toLower();
			if (renderer != "quick" && renderer != "standard" && renderer != "realistic")
				return MakeTextResult("Queued renderer must be quick, standard or realistic.", true);
			int samples;
			if (!ParseExportSamples(input, renderer, samples))
				return MakeTextResult("samples must be an integer from 1 to 256 for Realistic rendering only.", true);
			entry.options = QJsonObject{{"output_path", entry.outputPath}, {"camera_save_id", input["camera_save_id"]},
				{"width", width}, {"height", height}, {"fps", fps}, {"bitrate", bitrate}, {"renderer", renderer},
				{"start_frame", start}, {"end_frame", end}, {"include_audio", input["include_audio"].toBool()},
				{"watermark", input["watermark"].toBool()}};
			if (samples)
				entry.options["samples"] = samples;
			accepted.append(entry);
		}
		const auto previousSize = renderQueue.size();
		const qulonglong previousId = renderQueueNextId;
		if (renderQueueNextId > std::numeric_limits<qulonglong>::max() - qulonglong(accepted.size()))
			return MakeTextResult("Render queue ID space exhausted.", true);
		for (RenderQueueEntry& entry : accepted)
		{
			entry.id = QString::number(++renderQueueNextId);
			renderQueue.append(entry);
		}
		if (!PersistRenderQueue())
		{
			renderQueue.resize(previousSize);
			renderQueueNextId = previousId;
			return MakeTextResult(renderQueuePersistenceError, true);
		}
		renderQueuePauseReason.clear();
		return MakeJsonResult(RenderQueueStatus());
	}

	QJsonObject McpServer::ToolRenderQueueControl(const QJsonObject& args)
	{
		if (renderQueuePersistenceBlocked)
			return MakeTextResult(renderQueuePersistenceError, true);
		const QString action = args["action"].toString().toLower();
		if (action == "start" || action == "resume")
		{
			bool pending = false;
			for (const RenderQueueEntry& entry : renderQueue)
				pending |= entry.phase == RenderQueueEntry::Phase::Pending;
			if (!pending && renderQueueActive < 0)
				return MakeTextResult("No pending render queue jobs.", true);
			if (!PersistRenderQueue())
				return MakeTextResult(renderQueuePersistenceError, true);
			renderQueueRunning = true;
			renderQueuePauseReason.clear();
		}
		else if (action == "pause")
		{
			renderQueueRunning = false;
			renderQueuePauseReason = "paused by user";
		}
		else if (action == "open_next_project")
		{
			if (renderQueueRunning || renderQueueActive >= 0 || lastExport.Active() || !RenderQueueEditorIdle())
				return MakeTextResult("Pause the queue and wait for the editor to become idle before opening a project.", true);
			if (global::_app->project_changed)
				return MakeTextResult("Save or discard the current project's changes explicitly before opening another project.", true);
			const RenderQueueEntry* next = nullptr;
			for (const RenderQueueEntry& entry : renderQueue)
				if (entry.phase == RenderQueueEntry::Phase::Pending)
				{
					next = &entry;
					break;
				}
			if (!next)
				return MakeTextResult("No pending render queue jobs.", true);
			const QString target = next->projectPath;
			const QByteArray expected = next->projectDigest;
			if (!args["project_path"].isString() || RenderQueuePathKey(args["project_path"].toString()) != RenderQueuePathKey(target))
				return MakeTextResult("project_path must match the next_project_path from queue status.", true);
			QString path;
			QByteArray digest;
			if (!RenderQueueFileSnapshot(target, path, digest) || RenderQueuePathKey(path) != RenderQueuePathKey(target) ||
				digest != expected || QFileInfo(path).suffix() != "miproject")
				return MakeTextResult("The next queued project file changed or is unavailable. The current project was not closed.", true);
			QString current;
			QByteArray currentDigest;
			if (!RenderQueueProjectSnapshot(current, currentDigest))
				return MakeTextResult("The current project is not safely saved. Open the next project manually after resolving it.", true);
			if (RenderQueuePathKey(current) == RenderQueuePathKey(path))
			{
				if (currentDigest != expected)
					return MakeTextResult("The active project no longer matches the queued snapshot.", true);
				renderQueuePauseReason = "queued project already active; resume explicitly";
				return MakeJsonResult(RenderQueueStatus());
			}
			QScopedValueRollback<bool> guard(dispatching, true);
			if (!project_load(ScopeAny(global::_app->id), StringType(path)))
				return MakeTextResult("The native editor could not open the next queued project.", true);
			QString loaded;
			QByteArray loadedDigest;
			if (!RenderQueueFileSnapshot(global::_app->project_file.ToStr().QStr(), loaded, loadedDigest) ||
				RenderQueuePathKey(loaded) != RenderQueuePathKey(target) || loadedDigest != expected)
			{
				renderQueuePauseReason = "opened project did not match the queued snapshot";
				return MakeTextResult(renderQueuePauseReason, true);
			}
			renderQueuePauseReason = "queued project opened; wait for assets and resume explicitly";
		}
		else if (action == "move")
		{
			if (renderQueueRunning || renderQueueActive >= 0 || lastExport.Active())
				return MakeTextResult("Pause the queue and wait for the active render before reordering.", true);
			const QString direction = args["direction"].toString();
			if (direction != "up" && direction != "down")
				return MakeTextResult("Move direction must be up or down.", true);
			const QString id = args["job_id"].toString();
			int index = -1;
			for (int i = 0; i < renderQueue.size(); ++i)
				if (renderQueue[i].id == id)
				{
					index = i;
					break;
				}
			if (index < 0)
				return MakeTextResult("Render queue job not found.", true);
			if (renderQueue[index].phase != RenderQueueEntry::Phase::Pending)
				return MakeTextResult("Only pending queue jobs can be reordered.", true);
			const int step = direction == "up" ? -1 : 1;
			int other = index + step;
			while (other >= 0 && other < renderQueue.size() && renderQueue[other].phase != RenderQueueEntry::Phase::Pending)
				other += step;
			if (other < 0 || other >= renderQueue.size())
				return MakeTextResult("No pending job in that direction.", true);
			std::swap(renderQueue[index], renderQueue[other]);
			if (!PersistRenderQueue())
			{
				std::swap(renderQueue[index], renderQueue[other]);
				return MakeTextResult(renderQueuePersistenceError, true);
			}
			renderQueuePauseReason = "pending jobs reordered; resume explicitly";
		}

		else if (action == "remove" || action == "reorder")
		{
			if (renderQueueRunning || renderQueueActive >= 0 || lastExport.Active())
				return MakeTextResult("Pause the queue and wait for the active render before editing records.", true);
			const QJsonArray ids = args["job_ids"].toArray();
			if (args.size() != 2 || !args["job_ids"].isArray() || ids.isEmpty() || ids.size() > RenderQueueMaxJobs)
				return MakeTextResult("Provide 1 to 64 distinct job_ids.", true);
			QHash<QString, int> indices;
			QVector<int> pending;
			for (int i = 0; i < renderQueue.size(); ++i)
			{
				indices.insert(renderQueue[i].id, i);
				if (renderQueue[i].phase == RenderQueueEntry::Phase::Pending)
					pending.append(i);
			}
			QSet<QString> seen;
			QVector<int> requested;
			for (const QJsonValue& value : ids)
			{
				const QString id = value.toString();
				if (!value.isString() || !indices.contains(id) || seen.contains(id))
					return MakeTextResult("Each job_id must identify a distinct queue record.", true);
				const int index = indices.value(id);
				if (renderQueue[index].phase == RenderQueueEntry::Phase::Running ||
					(action == "reorder" && renderQueue[index].phase != RenderQueueEntry::Phase::Pending))
					return MakeTextResult("Running records cannot be edited; only pending jobs can be reordered.", true);
				seen.insert(id);
				requested.append(index);
			}
			auto next = renderQueue;
			if (action == "reorder")
			{
				if (requested.size() != pending.size())
					return MakeTextResult("Specify the complete pending job order.", true);
				if (requested == pending)
					return MakeJsonResult(RenderQueueStatus());
				for (int i = 0; i < pending.size(); ++i)
					next[pending[i]] = renderQueue[requested[i]];
			}
			else
				for (int i = next.size() - 1; i >= 0; --i)
					if (seen.contains(next[i].id))
						next.removeAt(i);
			renderQueue.swap(next);
			if (!PersistRenderQueue())
			{
				renderQueue.swap(next);
				return MakeTextResult(renderQueuePersistenceError, true);
			}
			renderQueuePauseReason = action == "reorder" ? "pending jobs reordered; resume explicitly" : "records removed; output files retained";
		}
		else if (action == "clear")
		{
			if (renderQueueRunning || renderQueueActive >= 0)
				return MakeTextResult("Pause the queue and wait for its active render before clearing.", true);
			const auto previous = renderQueue;
			renderQueue.clear();
			if (!PersistRenderQueue())
			{
				renderQueue = previous;
				return MakeTextResult(renderQueuePersistenceError, true);
			}
			renderQueuePauseReason.clear();
		}
		else if (action == "cancel" || action == "retry")
		{
			const QString id = args["job_id"].toString();
			int index = -1;
			for (int i = 0; i < renderQueue.size(); ++i)
				if (renderQueue[i].id == id)
				{
					index = i;
					break;
				}
			if (index < 0)
				return MakeTextResult("Render queue job not found.", true);
			RenderQueueEntry& entry = renderQueue[index];
			if (action == "cancel")
			{
				if (entry.phase == RenderQueueEntry::Phase::Pending)
				{
					entry.phase = RenderQueueEntry::Phase::Cancelled;
					if (!PersistRenderQueue())
					{
						entry.phase = RenderQueueEntry::Phase::Pending;
						return MakeTextResult(renderQueuePersistenceError, true);
					}
				}
				else if (index == renderQueueActive && lastExport.id == entry.nativeId && lastExport.RequestCancel())
				{
					renderQueueRunning = false;
					renderQueuePauseReason = "cancel requested";
				}
				else if (entry.phase != RenderQueueEntry::Phase::Cancelled)
					return MakeTextResult("Only pending or running queue jobs can be cancelled.", true);
			}
			else
			{
				if (renderQueueRunning || renderQueueActive >= 0 ||
					(entry.phase != RenderQueueEntry::Phase::Failed && entry.phase != RenderQueueEntry::Phase::Cancelled))
					return MakeTextResult("Retry requires a stopped queue and failed or cancelled job.", true);
				QString output;
				if (!RenderQueueOutputPath(entry.outputPath, output) || output != entry.outputPath)
					return MakeTextResult("Retry requires an unused output path.", true);
				const RenderQueueEntry previous = entry;
				if (!entry.temporaryPath.isEmpty() && !entry.retainedTemporaryPaths.contains(entry.temporaryPath))
				{
					if (entry.retainedTemporaryPaths.size() >= 64)
						return MakeTextResult("Too many retained temporary outputs; clear the queue records to start a new job.", true);
					entry.retainedTemporaryPaths.append(entry.temporaryPath);
				}
				entry.phase = RenderQueueEntry::Phase::Pending;
				entry.error.clear();
				entry.temporaryPath.clear();
				entry.nativeId = entry.frames = 0;
				if (!PersistRenderQueue())
				{
					entry = previous;
					return MakeTextResult(renderQueuePersistenceError, true);
				}
				renderQueuePauseReason.clear();
			}
		}
		else
			return MakeTextResult("Queue action must be start, pause, resume, cancel, retry, clear, move, remove, reorder or open_next_project.", true);
		return MakeJsonResult(RenderQueueStatus());
	}

	void McpServer::PumpRenderQueue()
	{
		if ((!renderQueueRunning && renderQueueActive < 0) || dispatching || !global::_app)
			return;
		QScopedValueRollback<bool> guard(dispatching, true);
		if (renderQueueActive >= 0)
		{
			RenderQueueEntry& entry = renderQueue[renderQueueActive];
			if (lastExport.id != entry.nativeId)
			{
				entry.phase = RenderQueueEntry::Phase::Failed;
				entry.error = "native export job changed";
			}
			else
			{
				entry.frames = lastExport.frames;
				entry.total = lastExport.total;
				if (lastExport.Active() || global::_app->window_state.QStr() == "export_movie")
				{
					if (!renderQueueCheckpoint.isValid() || renderQueueCheckpoint.elapsed() >= 5000)
					{
						renderQueueCheckpoint.restart();
						if (!PersistRenderQueue())
						{
							renderQueueRunning = false;
							renderQueuePauseReason = "manifest write failed";
						}
					}
					return;
				}
				if (lastExport.phase == ExportPhase::Succeeded)
				{
					QFileInfo temporary(entry.temporaryPath);
					QString output;
					if (!temporary.isFile() || temporary.size() <= 0 ||
						!RenderQueueOutputPath(entry.outputPath, output) || output != entry.outputPath ||
						!QFile::rename(entry.temporaryPath, entry.outputPath))
					{
						entry.phase = RenderQueueEntry::Phase::Failed;
						entry.error = "could not publish completed video; temporary output retained";
					}
					else
					{
						entry.phase = RenderQueueEntry::Phase::Succeeded;
						entry.temporaryPath.clear();
						lastExport.path = entry.outputPath.toStdString();
						ScopeAny scope(global::_app->id);
						toast_new(scope, e_toast_POSITIVE, text_get({StringType("alert/export_movie")}));
						toast_add_action(scope, StringType("alert/export_movie_view"), ID_open_url, StringType(entry.outputPath));
					}
				}
				else
				{
					entry.phase = lastExport.phase == ExportPhase::Cancelled ?
						RenderQueueEntry::Phase::Cancelled : RenderQueueEntry::Phase::Failed;
					entry.error = QString::fromStdString(lastExport.error);
					if (entry.error.isEmpty() && entry.phase == RenderQueueEntry::Phase::Cancelled)
						entry.error = "cancelled; temporary output retained";
				}
			}
			if (entry.phase != RenderQueueEntry::Phase::Succeeded)
			{
				renderQueueRunning = false;
				renderQueuePauseReason = "job did not complete";
			}
			renderQueueActive = -1;
			if (!PersistRenderQueue())
			{
				renderQueueRunning = false;
				renderQueuePauseReason = "manifest write failed";
			}
		}
		if (!renderQueueRunning || lastExport.Active() || !RenderQueueEditorIdle())
			return;
		int index = -1;
		for (int i = 0; i < renderQueue.size(); ++i)
			if (renderQueue[i].phase == RenderQueueEntry::Phase::Pending)
			{
				index = i;
				break;
			}
		if (index < 0)
		{
			renderQueueRunning = false;
			return;
		}
		RenderQueueEntry& entry = renderQueue[index];
		QString path;
		QByteArray digest;
		if (!RenderQueueProjectSnapshot(path, digest) || path != entry.projectPath || digest != entry.projectDigest)
		{
			renderQueueRunning = false;
			renderQueuePauseReason = "saved project changed or is not active; open " + entry.projectPath + " and resume";
			return;
		}
		auto fail = [&](const QString& error)
		{
			entry.phase = RenderQueueEntry::Phase::Failed;
			entry.error = error;
			renderQueueRunning = false;
			renderQueuePauseReason = "job did not start";
			PersistRenderQueue();
		};
		QString output;
		const qulonglong expected = ExportJob::FrameCount(entry.options["start_frame"].toDouble(),
			entry.options["end_frame"].toDouble(), global::_app->project_tempo.ToReal(), entry.options["fps"].toInt());
		if (!QueueManifestOptions(entry.options, entry.outputPath) || expected != entry.total ||
			!FindCameraByArg(entry.options) || !RenderQueueOutputPath(entry.outputPath, output) || output != entry.outputPath)
		{
			fail("queued camera or unused output path is no longer available");
			return;
		}
		{
			const QFileInfo destination(entry.outputPath);
			QTemporaryFile temporary(destination.absoluteDir().filePath(".mineimator-render-XXXXXX." + destination.suffix().toLower()));
			if (!temporary.open())
			{
				fail("could not create temporary video output");
				return;
			}
			const RenderQueueEntry previous = entry;
			entry.temporaryPath = temporary.fileName();
			temporary.close();
			if (entry.attempts == std::numeric_limits<int>::max())
			{
				entry = previous;
				fail("render queue retry limit reached");
				return;
			}
			++entry.attempts;
			entry.phase = RenderQueueEntry::Phase::Running;
			entry.frames = 0;
			if (!PersistRenderQueue())
			{
				entry = previous;
				renderQueueRunning = false;
				renderQueuePauseReason = "manifest write failed; render not started";
				return;
			}
			temporary.setAutoRemove(false);
		}
		QJsonObject options = entry.options;
		options["output_path"] = entry.temporaryPath;
		const QJsonObject result = ToolExportVideo(options);
		if (result["isError"].toBool() || !lastExport.Active())
		{
			const QJsonArray content = result["content"].toArray();
			fail(content.isEmpty() ? QString("native export did not start") : content[0].toObject()["text"].toString("native export did not start"));

			return;
		}
		entry.nativeId = lastExport.id;
		entry.frames = lastExport.frames;
		entry.total = lastExport.total;
		entry.phase = RenderQueueEntry::Phase::Running;
		lastExport.queueStarted = true;
		renderQueueActive = index;
		renderQueueCheckpoint.start();
	}


	void action_show_render_queue(ScopeAny self)
	{
		if (App && App->mcpServer && App->mainWindow)
		{
			popup_close(ScopeAny(global::_app->id));
			App->mcpServer->ShowRenderQueue(App->mainWindow);
		}
	}

	void McpServer::ShowRenderQueue(QWidget* parent)
	{
		if (renderQueueDialog)
		{
			renderQueueDialog->raise();
			renderQueueDialog->activateWindow();
			return;
		}
		auto* dialog = new QDialog(parent);
		renderQueueDialog = dialog;
		dialog->setObjectName("renderQueueDialog");
		dialog->setWindowTitle("Render queue");
		dialog->setAttribute(Qt::WA_DeleteOnClose);
		dialog->setWindowModality(Qt::NonModal);
		dialog->resize(820, 520);
		auto* layout = new QVBoxLayout(dialog);
		auto* description = new QLabel("Saved queue for multiple projects. Add jobs from the active saved project. Open the next project and resume explicitly. Opening another project resets editor undo history and selection. Closing this window does not stop rendering. Retry starts the job again.", dialog);
		description->setWordWrap(true);
		layout->addWidget(description);
		auto* form = new QFormLayout;
		layout->addLayout(form);
		auto* cameras = new QComboBox(dialog);
		cameras->setObjectName("queueCamera");
		form->addRow("Camera", cameras);
		auto* output = new QLineEdit(dialog);
		output->setObjectName("queueOutput");
		auto* browse = new QPushButton("Browse...", dialog);
		auto* outputRow = new QHBoxLayout;
		outputRow->addWidget(output);
		outputRow->addWidget(browse);
		form->addRow("New video file", outputRow);
		auto* width = new QSpinBox(dialog);
		auto* height = new QSpinBox(dialog);
		auto* fps = new QSpinBox(dialog);
		auto* bitrate = new QSpinBox(dialog);
		width->setObjectName("queueWidth");
		height->setObjectName("queueHeight");
		fps->setObjectName("queueFps");
		width->setRange(64, 3840);
		height->setRange(64, 2160);
		fps->setRange(1, 240);
		bitrate->setRange(1, 100000000);
		width->setValue(global::_app ? int(std::clamp(global::_app->project_video_width.ToInt(), IntType(64), IntType(3840))) : 1280);
		height->setValue(global::_app ? int(std::clamp(global::_app->project_video_height.ToInt(), IntType(64), IntType(2160))) : 720);
		fps->setValue(30);
		bitrate->setValue(4000000);
		auto* sizeRow = new QHBoxLayout;
		sizeRow->addWidget(width);
		sizeRow->addWidget(new QLabel("×", dialog));
		sizeRow->addWidget(height);
		sizeRow->addWidget(new QLabel("FPS", dialog));
		sizeRow->addWidget(fps);
		sizeRow->addWidget(new QLabel("Bitrate", dialog));
		sizeRow->addWidget(bitrate);
		form->addRow("Video", sizeRow);
		auto* start = new QDoubleSpinBox(dialog);
		auto* end = new QDoubleSpinBox(dialog);
		start->setObjectName("queueStartFrame");
		end->setObjectName("queueEndFrame");
		start->setRange(0, 10000000);
		end->setRange(0.01, 10000000);
		start->setDecimals(2);
		end->setDecimals(2);
		end->setValue(global::_app ? std::max(1.0, global::_app->timeline_length.ToReal()) : 72.0);
		auto* rangeRow = new QHBoxLayout;
		rangeRow->addWidget(start);
		rangeRow->addWidget(new QLabel("to", dialog));
		rangeRow->addWidget(end);
		form->addRow("Frame range", rangeRow);
		auto* renderer = new QComboBox(dialog);
		renderer->setObjectName("queueRenderer");
		renderer->addItem("Realistic", "realistic");
		renderer->addItem("Standard", "standard");
		renderer->addItem("Quick", "quick");
		auto* samples = new QSpinBox(dialog);
		samples->setObjectName("queueSamples");
		samples->setRange(0, 256);
		samples->setSpecialValueText("Project");
		samples->setValue(0);
		QObject::connect(renderer, QOverload<int>::of(&QComboBox::currentIndexChanged), dialog, [renderer, samples](int)
		{
			samples->setEnabled(renderer->currentData().toString() == "realistic");
		});
		auto* audio = new QCheckBox("Include audio", dialog);
		auto* watermark = new QCheckBox("Watermark", dialog);
		auto* settingRow = new QHBoxLayout;
		settingRow->addWidget(renderer);
		settingRow->addWidget(new QLabel("Samples", dialog));
		settingRow->addWidget(samples);
		settingRow->addWidget(audio);
		settingRow->addWidget(watermark);
		settingRow->addStretch();
		form->addRow("Renderer", settingRow);
		auto* add = new QPushButton("Add job", dialog);
		add->setObjectName("queueAdd");
		layout->addWidget(add);
		auto* sequenceFolder = new QLineEdit(dialog);
		sequenceFolder->setObjectName("sequenceFolder");
		auto* sequenceAlpha = new QCheckBox("Transparent PNG", dialog);
		sequenceAlpha->setObjectName("sequenceAlpha");
		auto* sequenceCompression = new QSpinBox(dialog);
		sequenceCompression->setObjectName("sequenceCompression");
		sequenceCompression->setRange(-1, RenderMaxPngCompression);
		sequenceCompression->setSpecialValueText("Default");
		sequenceCompression->setValue(-1);
		sequenceCompression->setToolTip("Lossless PNG compression: 0 is none; 9 is highest. Pixels do not change.");
		auto* sequenceExport = new QPushButton("Export PNG sequence", dialog);
		sequenceExport->setObjectName("sequenceExport");
		auto* sequenceRow = new QHBoxLayout;
		sequenceRow->addWidget(sequenceFolder);
		sequenceRow->addWidget(sequenceAlpha);
		sequenceRow->addWidget(sequenceExport);
		form->addRow("New PNG folder", sequenceRow);
		form->addRow("PNG compression (lossless)", sequenceCompression);
		auto* table = new QTableWidget(0, 7, dialog);
		table->setObjectName("queueJobs");
		table->setHorizontalHeaderLabels({"Job", "Camera", "Output", "State", "Progress", "Attempts / error", "Project"});
		table->setSelectionBehavior(QAbstractItemView::SelectRows);
		table->setSelectionMode(QAbstractItemView::SingleSelection);
		table->setEditTriggers(QAbstractItemView::NoEditTriggers);
		table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
		table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
		layout->addWidget(table, 1);
		auto* controls = new QHBoxLayout;
		layout->addLayout(controls);
		auto* run = new QPushButton("Start / resume", dialog);
		auto* openNext = new QPushButton("Open next project", dialog);
		openNext->setObjectName("queueOpenNextProject");
		auto* pause = new QPushButton("Pause", dialog);
		auto* cancel = new QPushButton("Cancel selected", dialog);
		auto* moveUp = new QPushButton("Move up", dialog);
		moveUp->setObjectName("queueMoveUp");
		auto* moveDown = new QPushButton("Move down", dialog);
		moveDown->setObjectName("queueMoveDown");
		auto* retry = new QPushButton("Retry selected", dialog);
		auto* remove = new QPushButton("Remove record", dialog);
		remove->setObjectName("queueRemove");
		remove->setToolTip("Remove the selected queue record without deleting any output files.");
		auto* clear = new QPushButton("Clear list", dialog);
		run->setObjectName("queueRun");
		pause->setObjectName("queuePause");
		cancel->setObjectName("queueCancel");
		retry->setObjectName("queueRetry");
		clear->setObjectName("queueClear");
		for (auto* button : {moveUp, moveDown, openNext, run, pause, cancel, retry, remove, clear})
			controls->addWidget(button);
		auto* status = new QLabel(dialog);
		status->setObjectName("queueStatus");
		auto* message = new QLabel(dialog);
		message->setObjectName("queueMessage");
		message->setWordWrap(true);
		layout->addWidget(status);
		layout->addWidget(message);

		auto selectedId = [table]() -> QString
		{
			const int row = table->currentRow();
			return row >= 0 && table->item(row, 0) ? table->item(row, 0)->text() : QString();
		};
		auto refresh = [this, cameras, table, status, add, sequenceExport, run, openNext, pause, cancel, moveUp, moveDown, retry, remove, clear, selectedId]()
		{
			QVector<QPair<QString, QString>> entries;
			if (global::_app && IsAssetsReady())
				for (IntType id : Object::GetAll(ID_obj_timeline))
					if (auto* camera = ObjTypeOpt(obj_timeline, id); camera && camera->type == e_tl_type_CAMERA && !camera->delete_ready)
					{
						const QString sid = camera->save_id.ToStr().QStr();
						entries.append({camera->display_name.ToStr().QStr(), sid});
					}
			bool changed = cameras->count() != entries.size();
			for (int i = 0; !changed && i < entries.size(); ++i)
				changed = cameras->itemText(i) != entries[i].first || cameras->itemData(i).toString() != entries[i].second;
			if (changed)
			{
				const QString selected = cameras->currentData().toString();
				cameras->clear();
				for (const auto& item : entries)
					cameras->addItem(item.first, item.second);
				const int selectedIndex = cameras->findData(selected);
				if (selectedIndex >= 0)
					cameras->setCurrentIndex(selectedIndex);
			}
			const QJsonObject current = RenderQueueStatus();
			const QString activeProject = global::_app ? QFileInfo(global::_app->project_file.ToStr().QStr()).canonicalFilePath() : QString();
			const QString state = current["state"].toString();
			const QJsonArray jobs = current["jobs"].toArray();
			const QString selected = selectedId();
			QString selectedState;
			int selectedRow = -1;
			int firstPending = -1, lastPending = -1;
			bool pending = false;
			table->setRowCount(jobs.size());
			for (int row = 0; row < jobs.size(); ++row)
			{
				const QJsonObject job = jobs[row].toObject();
				const QString id = job["job_id"].toString();
				const QString phase = job["state"].toString();
				const QString camera = job["camera_save_id"].toString();
				const QString project = job["project_path"].toString();
				const int cameraIndex = RenderQueuePathKey(project) == RenderQueuePathKey(activeProject) ? cameras->findData(camera) : -1;
				if (phase == "pending")
				{
					if (!pending)
						firstPending = row;
					lastPending = row;
					pending = true;
				}
				QString detail = QString::number(job["attempts"].toInt());
				if (job.contains("error"))
					detail += ": " + job["error"].toString();
				if (job.contains("temporary_path") && phase != "running")
					detail += " [" + job["temporary_path"].toString() + "]";
				for (const QJsonValue& path : job["retained_temporary_paths"].toArray())
					detail += " [" + path.toString() + "]";
				const QStringList values{id, cameraIndex < 0 ? camera : cameras->itemText(cameraIndex),
					job["output_path"].toString(), phase,
					QString("%1 / %2").arg(job["frames_done"].toVariant().toLongLong()).arg(job["total_frames"].toVariant().toLongLong()), detail, project};
				for (int col = 0; col < values.size(); ++col)
				{
					auto* item = table->item(row, col);
					if (!item)
						table->setItem(row, col, new QTableWidgetItem(values[col]));
					else if (item->text() != values[col])
						item->setText(values[col]);
				}
				if (selected == id || (selected.isEmpty() && row == 0))
				{
					selectedRow = row;
					selectedState = phase;
				}
			}
			if (selectedRow < 0 && !jobs.isEmpty())
			{
				selectedRow = std::clamp(table->currentRow(), 0, jobs.size() - 1);
				selectedState = jobs[selectedRow].toObject()["state"].toString();
			}
			if (selectedRow >= 0 && table->currentRow() != selectedRow)
				table->selectRow(selectedRow);
			const bool stopped = state != "running" && state != "pausing";
			const bool idle = RenderQueueEditorIdle() && !lastExport.Active();
			const bool persistent = current["persistent"].toBool();
			add->setEnabled(persistent && stopped && cameras->count() && idle);
			sequenceExport->setEnabled(stopped && cameras->count() && idle);
			run->setEnabled(persistent && state != "running" && ((pending && idle) || state == "pausing"));
			openNext->setEnabled(persistent && stopped && idle && pending && !activeProject.isEmpty() && !global::_app->project_changed);
			pause->setEnabled(state == "running");
			cancel->setEnabled(selectedState == "pending" || selectedState == "running");
			const bool canMove = persistent && stopped && !lastExport.Active() && selectedState == "pending";
			moveUp->setEnabled(canMove && selectedRow > firstPending);
			moveDown->setEnabled(canMove && selectedRow < lastPending);
			retry->setEnabled(stopped && (selectedState == "failed" || selectedState == "cancelled"));
			remove->setEnabled(persistent && stopped && !lastExport.Active() && selectedRow >= 0 && selectedState != "running");
			clear->setEnabled(stopped && !jobs.isEmpty());
			status->setText(state + (current.contains("pause_reason") ? ": " + current["pause_reason"].toString() : QString()) +
				(current.contains("persistence_error") ? " — " + current["persistence_error"].toString() : QString()));
		};
		auto showResult = [message](const QJsonObject& result)
		{
			const QJsonArray content = result["content"].toArray();
			message->setText(result["isError"].toBool() && !content.isEmpty() ? content[0].toObject()["text"].toString() : QString());
		};
		QObject::connect(browse, &QPushButton::clicked, dialog, [dialog, output]()
		{
			QString path = QFileDialog::getSaveFileName(dialog, "New video file", output->text(),
				"Video (*.mp4 *.mov *.wmv)", nullptr, QFileDialog::DontConfirmOverwrite);
			if (!path.isEmpty())
				output->setText(QFileInfo(path).suffix().isEmpty() ? path + ".mp4" : path);
		});
		QObject::connect(add, &QPushButton::clicked, dialog, [=]()
		{
			QJsonObject job{{"output_path", output->text()}, {"camera_save_id", cameras->currentData().toString()},
				{"width", width->value()}, {"height", height->value()}, {"fps", fps->value()}, {"bitrate", bitrate->value()},
				{"start_frame", start->value()}, {"end_frame", end->value()}, {"renderer", renderer->currentData().toString()},
				{"include_audio", audio->isChecked()}, {"watermark", watermark->isChecked()}};
			if (renderer->currentData().toString() == "realistic" && samples->value())
				job["samples"] = samples->value();
			const QJsonObject result = ToolRenderQueueAdd(QJsonObject{{"jobs", QJsonArray{job}}});
			showResult(result);
			if (!result["isError"].toBool())
				output->clear();
			refresh();
		});
		QObject::connect(sequenceExport, &QPushButton::clicked, dialog, [=]()
		{
			QJsonObject options{{"output_directory", sequenceFolder->text()}, {"camera_save_id", cameras->currentData().toString()},
				{"width", width->value()}, {"height", height->value()}, {"fps", fps->value()},
				{"start_frame", start->value()}, {"end_frame", end->value()}, {"renderer", renderer->currentData().toString()},
				{"remove_background", sequenceAlpha->isChecked()}, {"watermark", watermark->isChecked()}};
			if (renderer->currentData().toString() == "realistic" && samples->value())
				options["samples"] = samples->value();
			if (sequenceCompression->value() >= 0)
				options["png_compression"] = sequenceCompression->value();
			const QJsonObject result = ToolExportImageSequence(options);
			showResult(result);
			if (!result["isError"].toBool())
				dialog->close();
			else
				refresh();
		});
		auto command = [this, selectedId, showResult, refresh](const QString& action)
		{
			showResult(ToolRenderQueueControl(QJsonObject{{"action", action}, {"job_id", selectedId()}}));
			refresh();
		};
		QObject::connect(openNext, &QPushButton::clicked, dialog, [this, showResult, refresh]()
		{
			const QJsonObject state = RenderQueueStatus();
			showResult(ToolRenderQueueControl(QJsonObject{{"action", "open_next_project"}, {"project_path", state["next_project_path"]}}));
			refresh();
		});
		auto move = [this, selectedId, showResult, refresh](const QString& direction)
		{
			showResult(ToolRenderQueueControl(QJsonObject{{"action", "move"}, {"job_id", selectedId()}, {"direction", direction}}));
			refresh();
		};
		QObject::connect(moveUp, &QPushButton::clicked, dialog, [move]() { move("up"); });
		QObject::connect(moveDown, &QPushButton::clicked, dialog, [move]() { move("down"); });
		QObject::connect(run, &QPushButton::clicked, dialog, [command]() { command("resume"); });
		QObject::connect(pause, &QPushButton::clicked, dialog, [command]() { command("pause"); });
		QObject::connect(cancel, &QPushButton::clicked, dialog, [command]() { command("cancel"); });
		QObject::connect(retry, &QPushButton::clicked, dialog, [command]() { command("retry"); });
		QObject::connect(remove, &QPushButton::clicked, dialog, [this, selectedId, showResult, refresh]()
		{
			showResult(ToolRenderQueueControl(QJsonObject{{"action", "remove"}, {"job_ids", QJsonArray{selectedId()}}}));
			refresh();
		});
		QObject::connect(clear, &QPushButton::clicked, dialog, [command]() { command("clear"); });
		auto* timer = new QTimer(dialog);
		QObject::connect(timer, &QTimer::timeout, dialog, refresh);
		timer->start(200);
		refresh();
		dialog->show();
	}

	QJsonObject McpServer::ToolExportImageSequence(const QJsonObject& args)
	{
		if (renderQueueRunning || renderQueueActive >= 0 || lastExport.Active() || !RenderQueueEditorIdle())
			return MakeTextResult("Wait for the editor to become idle before exporting a PNG sequence.", true);
		const QSet<QString> allowed{"output_directory", "camera_save_id", "start_frame", "end_frame",
			"width", "height", "fps", "renderer", "remove_background", "watermark", "samples", "png_compression",
			"start_marker_save_id", "end_marker_save_id", "use_timeline_region", "resume_existing"};
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (!allowed.contains(it.key()))
				return MakeTextResult("Unknown PNG sequence option: " + it.key(), true);
		if (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty())
			return MakeTextResult("camera_save_id is required.", true);
		auto* camera = FindCameraByArg(args);
		if (!camera)
			return MakeTextResult("Camera timeline not found.", true);
		auto integer = [&](const char* key, double fallback, double minimum, double maximum, int& out)
		{
			if (args.contains(key) && !args[key].isDouble())
				return false;
			const double val = args[key].toDouble(fallback);
			if (!std::isfinite(val) || val != std::floor(val) || val < minimum || val > maximum)
				return false;
			out = int(val);
			return true;
		};
		int width, height, fps;
		if (!integer("width", global::_app->project_video_width.ToReal(), RenderMinSide, RenderMaxWidth, width) ||
			!integer("height", global::_app->project_video_height.ToReal(), RenderMinSide, RenderMaxHeight, height) ||
			!integer("fps", 30, 1, RenderMaxFps, fps))
			return MakeTextResult("Invalid PNG sequence dimensions or fps.", true);
		NativeCueRange range;
		const QString rangeError = ResolveNativeCueRange(args, range);
		if (!rangeError.isEmpty())
			return MakeTextResult(rangeError, true);
		if (!range.named() && (!args["start_frame"].isDouble() || !args["end_frame"].isDouble()))
			return MakeTextResult("Start and end frames must be numbers, or specify a cue range.", true);
		const double start = range.start, end = range.end;
		const uint64_t total = ExportJob::FrameCount(start, end, global::_app->project_tempo.ToReal(), fps);
		if (!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start || !total || total > RenderMaxFrames)
			return MakeTextResult("Invalid PNG sequence frame range (maximum 100000 output frames).", true);
		if ((args.contains("renderer") && !args["renderer"].isString()) ||
			(args.contains("remove_background") && !args["remove_background"].isBool()) ||
			(args.contains("watermark") && !args["watermark"].isBool()))
			return MakeTextResult("Invalid PNG sequence renderer or boolean options.", true);
		const QString rendererName = args["renderer"].toString("realistic").toLower();
		IntType renderer;
		if (rendererName == "quick") renderer = e_renderer_QUICK;
		else if (rendererName == "standard") renderer = e_renderer_STANDARD;
		else if (rendererName == "realistic") renderer = e_renderer_REALISTIC;
		else return MakeTextResult("Unknown renderer: " + rendererName, true);
		int samples;
		if (!ParseExportSamples(args, rendererName, samples))
			return MakeTextResult("samples must be an integer from 1 to 256 for Realistic rendering only.", true);
		int compression = -1;
		if (args.contains("png_compression") && !integer("png_compression", -1, 0, RenderMaxPngCompression, compression))
			return MakeTextResult("png_compression must be an integer from 0 to 9.", true);
		if (args.contains("resume_existing") && !args["resume_existing"].isBool())
			return MakeTextResult("resume_existing must be a boolean.", true);
		const bool resumeExisting = args["resume_existing"].toBool(false);
		if (!args["output_directory"].isString() || args["output_directory"].toString().trimmed().isEmpty())
			return MakeTextResult("output_directory is required.", true);
		QFileInfo requested(QDir::cleanPath(args["output_directory"].toString().trimmed()));
		const QString parent = requested.absoluteDir().canonicalPath();
		if (!requested.isAbsolute() || parent.isEmpty() || requested.fileName().isEmpty() || requested.isSymLink())
			return MakeTextResult("PNG export requires an absolute directory in an existing parent.", true);
		if (resumeExisting)
		{
			if (requested.exists() && !requested.isDir())
				return MakeTextResult("PNG resume target exists and is not a directory.", true);
			if (!requested.exists() && !QDir(parent).mkdir(requested.fileName()))
				return MakeTextResult("Could not create PNG output directory.", true);
		}
		else
		{
			if (requested.exists() || !QDir(parent).mkdir(requested.fileName()))
				return MakeTextResult("PNG export requires a new directory in an existing parent.", true);
		}
		const QString directory = QFileInfo(QDir(parent).filePath(requested.fileName())).canonicalFilePath();
		if (directory.isEmpty())
			return MakeTextResult("Could not resolve the newly created PNG output directory.", true);
		QScopedValueRollback<bool> guard(dispatching, true);
		auto* app = global::_app;
		ScopeAny scope(app->id);
		app->export_filename = StringType(QDir(directory).filePath("frame.png"));
		app->exportmovie_marker_previous = app->timeline_marker;
		app->exportmovie_format = StringType("png");
		app->exportmovie_framespersecond = fps;
		app->exportmovie_renderer = renderer;
		app->exportmovie_current_sound = null_;
		app->exportmovie_current_timeline = null_;
		app->exportmovie_marker_start = start;
		app->exportmovie_marker_end = end;
		app->exportmovie_width = RealType(width);
		app->exportmovie_height = RealType(height);
		lastExport.Begin("image_sequence", directory.toStdString(), total, true);
		lastExport.plan = ExportPlan{start, end, app->project_tempo.ToReal(), double(fps), width, height, std::nullopt,
			rendererName.toStdString(), false, args["remove_background"].toBool(), args["watermark"].toBool()};
		lastExport.SetSampleOverride(samples);
		lastExport.SetPngCompression(compression);
		lastExport.resumeExisting = resumeExisting;
		global::render_background = !args["remove_background"].toBool();
		global::render_hidden = false;
		global::render_watermark = args["watermark"].toBool();
		app->exportmovie_start = get_timer();
		app->exportmovie_frame_last_time = app->exportmovie_start;
		app->exportmovie_frame = 0;
		lastExport.PinCamera(camera->id, app->timeline_camera.ToInt(), camera->save_id.ToStr().ToStdString());
		export_start(scope, StringType("export_movie"));
		app->timeline_marker = start;
		action_tl_play_start(scope);
		app_update_animate(scope);
		QJsonObject result = SerializeExportStatus();
		result["started"] = true;
		result["width"] = width;
		result["height"] = height;
		result["fps"] = fps;
		result["start_frame"] = start;
		result["end_frame"] = end;
		return MakeJsonResult(result);
	}

	QJsonObject McpServer::ToolExportVideo(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image")
			return MakeTextResult("An export is already in progress.", true);

		NativeCueRange range;
		const QString rangeError = ResolveNativeCueRange(args, range);
		if (!rangeError.isEmpty())
			return MakeTextResult(rangeError, true);
		QString outPath = args["output_path"].toString().trimmed();
		if (outPath.isEmpty())
			return MakeTextResult("output_path is required.", true);
		if (QFileInfo(outPath).suffix().compare("png", Qt::CaseInsensitive) == 0)
			return MakeTextResult("Use export_image_sequence for PNG frames.", true);
		if (args.contains("png_compression"))
			return MakeTextResult("png_compression is only supported by export_image_sequence.", true);
		int samples;
		const QString requestedRenderer = args.contains("renderer") ? args["renderer"].toString().toLower() : QString("realistic");
		if (!ParseExportSamples(args, requestedRenderer, samples))
			return MakeTextResult("samples must be an integer from 1 to 256 for Realistic rendering only.", true);

		QString ext = QFileInfo(outPath).suffix().toLower();
		if (ext.isEmpty()) { ext = "mp4"; outPath += ".mp4"; }

		IntType width = args.contains("width") ? IntType(args["width"].toInt()) : global::_app->project_video_width.ToInt();
		IntType height = args.contains("height") ? IntType(args["height"].toInt()) : global::_app->project_video_height.ToInt();
		if (width <= 0) width = 1280;
		if (height <= 0) height = 720;
		width = IntType(std::ceil(double(width) / 2.0) * 2.0);
		height = IntType(std::ceil(double(height) / 2.0) * 2.0);

		RealType fps = args.contains("fps") ? args["fps"].toDouble() : 30.0;
		if (!std::isfinite(fps) || fps < 1 || fps != std::floor(fps) || fps > std::numeric_limits<int>::max())
			return MakeTextResult("fps must be a positive integer.", true);
		IntType bitrate = args.contains("bitrate") ? IntType(args["bitrate"].toInt()) : 4000000;
		BoolType includeAudio = args.contains("include_audio") ? BoolType(args["include_audio"].toBool()) : false;
		BoolType watermark = args.contains("watermark") ? BoolType(args["watermark"].toBool()) : false;

		IntType renderer = e_renderer_REALISTIC;
		if (args.contains("renderer") && args["renderer"].isString())
		{
			QString r = args["renderer"].toString().toLower();
			if (r == "standard") renderer = e_renderer_STANDARD;
			else if (r == "quick" || r == "low") renderer = e_renderer_QUICK;
			else renderer = e_renderer_REALISTIC;
		}

		obj_timeline* exportCamera = nullptr;
		if (args.contains("camera_save_id"))
		{
			exportCamera = FindCameraByArg(args);
			if (!exportCamera)
				return MakeTextResult("Camera timeline not found.", true);
		}

		RealType startFrame = range.named() ? range.start : (args.contains("start_frame") ? args["start_frame"].toDouble() : 0.0);
		RealType endFrame = range.named() ? range.end : (args.contains("end_frame") ? args["end_frame"].toDouble() : global::_app->timeline_length.ToReal());
		if (endFrame <= startFrame)
			endFrame = startFrame + global::_app->project_tempo.ToReal() * 3.0;

		uint64_t totalFrames = ExportJob::FrameCount(startFrame, endFrame, global::_app->project_tempo.ToReal(), fps);
		if (!totalFrames || (range.named() && totalFrames > RenderMaxFrames))
			return MakeTextResult("Invalid frame range or framerate.", true);
		QDir().mkpath(QFileInfo(outPath).absolutePath());

		popup_close(ScopeAny(global::_app->id));
		global::_app->export_filename = StringType(outPath);
		global::_app->exportmovie_marker_previous = global::_app->timeline_marker;
		global::_app->exportmovie_format = StringType(ext);
		global::_app->exportmovie_framespersecond = fps;
		global::_app->exportmovie_renderer = renderer;
		global::_app->exportmovie_current_sound = null_;
		global::_app->exportmovie_current_timeline = null_;
		global::_app->exportmovie_marker_start = startFrame;
		global::_app->exportmovie_marker_end = endFrame;
		global::_app->exportmovie_width = RealType(width);
		global::_app->exportmovie_height = RealType(height);

		lastExport.Begin("video", outPath.toStdString(), totalFrames, true);
		lastExport.plan = ExportPlan{startFrame, endFrame, global::_app->project_tempo.ToReal(), fps, width, height, int64_t(bitrate),
			renderer == e_renderer_QUICK ? "quick" : renderer == e_renderer_STANDARD ? "standard" : "realistic",
			bool(includeAudio), false, bool(watermark)};
		lastExport.SetSampleOverride(samples);
		QString fmt = (ext == "wmv") ? "asf" : ext;
		movie_set(RealType(width), RealType(height), bitrate, fps, includeAudio);
		VarType err = movie_start(StringType(outPath), StringType(fmt));
		if (err.ToInt() < 0)
		{
			lastExport.Fail("movie_start failed", err.ToInt());
			return MakeTextResult(QString("movie_start failed with error code %1").arg(err.ToInt()), true);
		}

		if (includeAudio)
		{
			withAll (obj_resource, global::_app->id)
			{
				if ((self->type == e_res_type_SOUND || self->is_video) && self->ready && self->sound_index != null_)
				{
					global::_app->exportmovie_current_sound = self->sound_index;
					self->sound_file_id = movie_audio_file_add(temp_file);
					if (self->sound_file_id < IntType(0))
					{
						lastExport.Fail("movie_audio_file_add failed", self->sound_file_id.ToInt());
						movie_done();
						return MakeTextResult(QString("movie_audio_file_add failed with error code %1").arg(self->sound_file_id.ToInt()), true);
					}
				}
			}
			withAll (obj_timeline, global::_app->id)
			{
				if (self->hide > 0)
					continue;
				self->modifier_shake_step = IntType(0);
				global::_app->exportmovie_current_timeline = self->id;
				if (self->type == e_tl_type_SURFACE && self->temp != null_)
				{
					VarType mediares, firstframe;
					withOne (Object, self->temp, self->id)
						mediares = temp_get_shape_texobj(self, static_cast<obj_timeline*>(Obj(self.otherId))->value_inherit.Value(e_value_TEXTURE_OBJ));
					firstframe = ds_list_size(self->keyframe_list) > IntType(0) ? VarType(static_cast<obj_keyframe*>(Obj(DsList(self->keyframe_list).Value(IntType(0))))->position) : VarType(0.0);
					if (mediares != null_ && Obj(mediares)->subAssetId == ID_obj_resource && idBool(mediares, is_video) && idBool(mediares, ready) && idInt(mediares, sound_index) != null_)
						movie_audio_plane_add(self->id, idInt(mediares, sound_index), firstframe, idReal(mediares, video_duration));
				}
				if (self->type != e_tl_type_AUDIO_TRACK)
					continue;
				for (IntType k = IntType(0); k < ds_list_size(self->keyframe_list); k++)
				{
					withOne (obj_keyframe, DsList(self->keyframe_list).Value(k), global::_app->id)
					{
						if (self->value.Value(e_value_SOUND_OBJ) != null_ && idBool(self->value.Value(e_value_SOUND_OBJ), ready) &&
							self->value.Value(e_value_SOUND_VOLUME) > IntType(0) && self->value.Value(e_value_SOUND_PITCH) > IntType(0) &&
							tl_keyframe_length(self->id) > IntType(0) &&
							self->position < global::_app->exportmovie_marker_end &&
							self->position + tl_keyframe_length(self->id) >= global::_app->exportmovie_marker_start)
						{
							VarType ret = movie_audio_sound_add(
								idVar(self->value.Value(e_value_SOUND_OBJ), sound_file_id),
								max({ IntType(0), self->position - global::_app->exportmovie_marker_start }) / global::_app->project_tempo,
								self->value.Value(e_value_SOUND_VOLUME),
								self->value.Value(e_value_SOUND_PITCH),
								self->value.Value(e_value_SOUND_START) + max({ IntType(0), global::_app->exportmovie_marker_start - self->position }) / global::_app->project_tempo,
								self->value.Value(e_value_SOUND_END));
							if (ret < IntType(0))
							{
								lastExport.Fail("movie_audio_sound_add failed", ret.ToInt());
								movie_done();
								return MakeTextResult(QString("movie_audio_sound_add failed with error code %1").arg(ret.ToInt()), true);
							}
						}
					}
				}
			}
		}

		global::render_background = true;
		global::render_hidden = false;
		global::render_watermark = watermark;
		global::_app->exportmovie_start = get_timer();
		global::_app->exportmovie_frame_last_time = global::_app->exportmovie_start;
		global::_app->exportmovie_frame = 0;
		if (exportCamera)
			lastExport.PinCamera(exportCamera->id, global::_app->timeline_camera.ToInt(),
				exportCamera->save_id.ToStr().ToStdString());
		export_start(ScopeAny(global::_app->id), StringType("export_movie"));
		global::_app->timeline_marker = startFrame;
		action_tl_play_start(ScopeAny(global::_app->id));
		app_update_animate(ScopeAny(global::_app->id));

		QJsonObject out;
		out["started"] = true;
		out["job_id"] = QString::number(qulonglong(lastExport.id));
		if (exportCamera)
			out["camera_save_id"] = exportCamera->save_id.ToStr().QStr();
		out["output_path"] = outPath;
		out["width"] = qint64(width);
		out["height"] = qint64(height);
		out["fps"] = fps;
		out["start_frame"] = startFrame;
		out["end_frame"] = endFrame;
		out["total_frames"] = qint64(lastExport.total);
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolImportAsset(const QJsonObject& args)
	{
		QString path = args["path"].toString().trimmed();
		QString typeStr = args["type"].toString().trimmed().toLower();
		if (path.isEmpty() || !QFileInfo::exists(path))
			return MakeTextResult("Asset file does not exist: " + path, true);

		IntType resType = -1;
		if (typeStr == "skin") resType = e_res_type_SKIN;
		else if (typeStr == "texture") resType = e_res_type_TEXTURE;
		else if (typeStr == "schematic" || typeStr == "scenery") resType = e_res_type_SCHEMATIC;
		else if (typeStr == "model") resType = e_res_type_MODEL;
		else if (typeStr == "sound" || typeStr == "audio") resType = e_res_type_SOUND;
		else if (typeStr == "font") resType = e_res_type_FONT;
		else if (typeStr == "pack") resType = e_res_type_PACK;
		else if (typeStr == "item_sheet") resType = e_res_type_ITEM_SHEET;
		else if (typeStr == "block_sheet") resType = e_res_type_BLOCK_SHEET;
		else if (typeStr == "particle_sheet") resType = e_res_type_PARTICLE_SHEET;
		else
			return MakeTextResult("Unknown resource type: " + typeStr, true);

		IntType resId = ImportResourceFile(path, resType);
		obj_resource* res = ObjTypeOpt(obj_resource, resId);
		if (!res)
			return MakeTextResult("Failed to import resource: " + path, true);

		global::_app->project_changed = true;
		project_update_counts();
		QJsonObject out;
		out["id"] = qint64(res->id);
		out["save_id"] = res->save_id.ToStr().QStr();
		out["type"] = typeStr;
		out["filename"] = res->filename.ToStr().QStr();
		out["display_name"] = res->display_name.ToStr().QStr();
		out["ready"] = bool(res->ready);
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolExportWorldSchematic(const QJsonObject& args)
	{
		auto readPoint = [](const QJsonValue& value, WorldVec& result) {
			if (!value.isArray() || value.toArray().size() != 3)
				return false;
			const QJsonArray a = value.toArray();
			for (int i = 0; i < 3; ++i)
			{
				const double v = a[i].toDouble(std::numeric_limits<double>::quiet_NaN());
				if (!std::isfinite(v) || v != std::floor(v) || v < -30000000 || v > 30000000)
					return false;
				result[i] = IntType(v);
			}
			return true;
		};
		WorldVec start, end;
		if (!readPoint(args["start"], start) || !readPoint(args["end"], end))
			return MakeTextResult("Start and end must contain three integer Minecraft coordinates.", true);
		const QString dimension = args["dimension"].toString();
		if (dimension != "overworld" && dimension != "the_nether" && dimension != "the_end")
			return MakeTextResult("Choose overworld, the_nether or the_end.", true);
		const QString root = args["world_path"].toString(), path = args["output_path"].toString();
		if (root.isEmpty() || path.isEmpty())
			return MakeTextResult("Specify the world folder and new output file.", true);
		try
		{
			World::ExportLocalSchematic(root, dimension, WorldBox(start, end), path);
		}
		catch (const QString& error)
		{
			return MakeTextResult(error, true);
		}
		return MakeJsonResult(QJsonObject{{"path", path}, {"dimension", dimension}, {"saved", true}});
	}

	static bool RigImageResource(obj_resource* resource)
	{
		return resource && (resource->type == e_res_type_TEXTURE || resource->type == e_res_type_SKIN ||
			resource->type == e_res_type_DOWNLOADED_SKIN);
	}


	static bool RigModelDependencies(obj_resource* resource, QSet<QString>& files)
	{
		if (resource->model_format != e_model_format_MIMODEL ||
			QFileInfo(resource->filename.ToStr().QStr()).suffix().compare("mimodel", Qt::CaseInsensitive) != 0)
			return false;
		for (IntType map : {resource->model_texture_map, resource->model_texture_material_map, resource->model_texture_normal_map})
		{
			if (map == null_)
				continue;
			if (!ds_map_valid(map))
				return false;
			for (VarType key = ds_map_find_first(map); !is_undefined(key); key = ds_map_find_next(map, key))
			{
				const QString name = key.ToStr().QStr();
				if (!RigPackage::ImageName(name) || DsMap(map).Value(key) == null_ ||
					(!files.contains(name) && files.size() >= 64))
					return false;
				files.insert(name);
			}
		}
		return !files.isEmpty();
	}


	static bool RigValueReferencesClosed(const VarType& values, const QSet<IntType>& ids, bool includeResources,
		QSet<IntType>& resources)
	{
		if (values.Arr().Size() < e_value_amount)
			return false;
		for (IntType vid = 0; vid < e_value_amount; ++vid)
		{
			if (!tl_value_is_obj(vid))
				continue;
			const VarType value = values.Value(vid);
			if (value == null_)
				continue;
			if ((tl_value_is_texture(vid) || vid == e_value_TEXT_FONT) &&
				(value == IntType(0) || value == project_pack_res || value == global::mc_res))
				continue;
			if (!value.IsInt() && !value.IsReal())
				return false;
			if (ids.contains(value.ToInt()))
				continue;
			if (!includeResources || !tl_value_is_texture(vid) || !RigImageResource(ObjTypeOpt(obj_resource, value.ToInt())))
				return false;
			resources.insert(value.ToInt());
		}
		return true;
	}

	QJsonObject McpServer::ToolExportRig(const QJsonObject& args)
	{
		if (HasChannelCurves())
			return MakeTextResult("Rig export cannot preserve independent curves yet. Save the project instead.", true);
		if (HasLiveAnimationTracks())
			return MakeTextResult("Rig export is unavailable while the project contains animation layers. Save the project instead.", true);
		if (global::_app->timeline_playing || global::frame_inline_target != null_ || global::_app->window_state.QStr() != "")
			return MakeTextResult("Pause playback and finish the active edit first.", true);
		obj_timeline* root = FindTimelineByArg(args);
		if (!root || root->parent != global::_app->id || root->part_of != null_)
			return MakeTextResult("Select the top-level root of a complete rig.", true);
		if (args.contains("include_resources") && !args["include_resources"].isBool())
			return MakeTextResult("include_resources must be a boolean.", true);
		const bool includeResources = args["include_resources"].toBool();
		const QFileInfo destination(args["output_path"].toString());
		if (!args["output_path"].isString() || !destination.isAbsolute() ||
			destination.suffix().compare("miobject", Qt::CaseInsensitive) != 0 ||
			destination.exists() || destination.isSymLink())
			return MakeTextResult("Specify a new absolute .miobject file.", true);
		const QFileInfo package(destination.absolutePath());
		if (includeResources ? (package.exists() || package.isSymLink() || !package.absoluteDir().exists()) :
			!destination.absoluteDir().exists())
			return MakeTextResult(includeResources ? "Specify a new dedicated package directory in an existing parent directory." :
				"Specify an existing output directory.", true);

		QVector<obj_timeline*> nodes{root};
		QSet<IntType> ids{root->id};
		QSet<QString> saveIds;
		for (int i = 0; i < nodes.size(); ++i)
		{
			obj_timeline* tl = nodes[i];
			const QString saveId = tl->save_id.ToStr().QStr();
			if (tl->type == e_tl_type_AREA_LIGHT && tl->area_disk > 0)
				return MakeTextResult("Rig export cannot preserve circular area lights yet. Save the project instead.", true);
			if (saveId.isEmpty() || saveIds.contains(saveId))
				return MakeTextResult("Invalid rig timeline IDs.", true);
			saveIds.insert(saveId);
			switch (tl->type.ToInt())
			{
				case e_tl_type_PARTICLE_SPAWNER:
				case e_tl_type_AUDIO_TRACK:
				case e_tl_type_SCENERY:
				case e_tl_type_STRUCTURE:
				case e_tl_type_ENVIRONMENT:
					return MakeTextResult("This rig contains an unsupported timeline type.", true);
			}
			if (List* children = FindList(tl->tree_list))
				for (IntType j = 0; j < children->vec.size(); ++j)
				{
					const IntType id = children->vec[j].value.ToInt();
					obj_timeline* child = ObjTypeOpt(obj_timeline, id);
					if (!child || child->parent != tl->id || ids.contains(id) || nodes.size() >= 256)
						return MakeTextResult("Invalid rig hierarchy or more than 256 timelines.", true);
					ids.insert(id);
					nodes.append(child);
				}
		}

		QSet<IntType> resources;
		int keyframes = 0;
		for (obj_timeline* tl : nodes)
		{
			if ((tl->part_of != null_ && !ids.contains(tl->part_of.ToInt())) ||
				(tl->part_root != null_ && !ids.contains(tl->part_root.ToInt())) ||
				!RigValueReferencesClosed(VarType(tl->value_default), ids, includeResources, resources) ||
				(!tl->animated && !RigValueReferencesClosed(tl->value, ids, includeResources, resources)))
				return MakeTextResult("Rig contains references outside its hierarchy: " + tl->display_name.ToStr().QStr(), true);
			if (List* parts = FindList(tl->part_list))
				for (IntType j = 0; j < parts->vec.size(); ++j)
					if (!ids.contains(parts->vec[j].value.ToInt()))
						return MakeTextResult("Rig is missing a model part.", true);
			if (List* frames = FindList(tl->keyframe_list))
			{
				if (frames->vec.size() > 16384 - keyframes)
					return MakeTextResult("Rig export is limited to 16384 keyframes.", true);
				keyframes += frames->vec.size();
				for (IntType j = 0; j < frames->vec.size(); ++j)
				{
					obj_keyframe* frame = ObjTypeOpt(obj_keyframe, frames->vec[j].value.ToInt());
					if (!frame || !RigValueReferencesClosed(frame->value, ids, includeResources, resources))
						return MakeTextResult("Rig contains keyframe references outside its hierarchy.", true);
				}
			}
		}

		QDir stageParent = includeResources ? package.absoluteDir() : destination.absoluteDir();
		QTemporaryDir stage(stageParent.filePath(".minions-rig-XXXXXX"));
		if (!stage.isValid())
			return MakeTextResult("Could not create rig export staging directory.", true);
		const QString staged = stage.filePath(includeResources ? destination.fileName() : QString("rig.miobject"));
		QHash<QString, QString> packageResources;
		QHash<QString, QSet<QString>> modelDependencies;
		{
			QList<QPair<BoolType*, BoolType>> flags;
			withAll (obj_template, noone)
				flags.append(qMakePair(&self->save, self->save));
			withAll (obj_timeline, noone)
				flags.append(qMakePair(&self->save, self->save));
			withAll (obj_resource, noone)
				flags.append(qMakePair(&self->save, self->save));
			auto restore = qScopeGuard([&]() {
				for (const auto& flag : flags)
					*flag.first = flag.second;
			});
			QScopedValueRollback<StringType> loadFolder(global::load_folder, global::_app->project_folder);
			QScopedValueRollback<StringType> saveFolder(global::save_folder, global::load_folder);
			QScopedValueRollback<VarType> jsonFilename(global::json_filename);
			QScopedValueRollback<IntType> jsonIndent(global::json_indent);
			QScopedValueRollback<BoolType> jsonEmpty(global::json_empty);
			QScopedValueRollback<BoolType> jsonComma(global::json_add_comma);
			QScopedValueRollback<IntType> buffer(global::buffer_current);
			project_save_start(StringType(staged), false);
			tl_save(ScopeAny(root->id));
			for (IntType id : resources)
				ObjTypeOpt(obj_resource, id)->save = true;
			project_save_objects(ScopeAny(global::_app->id));
			if (!project_save_done())
				return MakeTextResult("Could not serialize rig.", true);
			withAll (obj_resource, noone)
				if (self->save && self->id != global::mc_res)
				{
					if (!includeResources || packageResources.size() >= 64)
						return MakeTextResult("Rig requires an unsupported external resource.", true);
					const QString key = self->save_id.ToStr().QStr();
					if (self->type == e_res_type_MODEL)
					{
						QSet<QString> dependencies;
						if (!RigModelDependencies(ObjTypeOpt(obj_resource, self->id), dependencies))
							return MakeTextResult("Model requires unsupported or missing texture dependencies.", true);
						modelDependencies.insert(key, dependencies);
					}
					else if (!RigImageResource(ObjTypeOpt(obj_resource, self->id)))
						return MakeTextResult("Rig requires an unsupported external resource.", true);
					const QString name = self->filename.ToStr().QStr();
					if (key.isEmpty() || packageResources.contains(key) || !RigPackage::FlatName(name))
						return MakeTextResult("Rig contains an invalid resource filename.", true);
					packageResources.insert(key, name);
				}
			withAll (obj_timeline, noone)
				if (self->save && !ids.contains(self->id))
					return MakeTextResult("Rig references a timeline outside its hierarchy.", true);
		}

		QFile file(staged);
		if (!file.open(QIODevice::ReadOnly) || file.size() > 32 * 1024 * 1024)
			return MakeTextResult("Could not read bounded rig export.", true);
		const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
		file.close();
		const QJsonObject data = document.object();
		if (!document.isObject() || !data["timelines"].isArray() || !data["resources"].isArray() ||
			data["resources"].toArray().size() != packageResources.size() || data["timelines"].toArray().size() != nodes.size())
			return MakeTextResult("Rig export contains unexpected dependencies.", true);
		for (const QJsonValue& value : data["timelines"].toArray())
		{
			const QString id = value.toObject()["id"].toString();
			if (!saveIds.remove(id))
				return MakeTextResult("Serialized rig does not match the requested hierarchy.", true);
		}
		if (!saveIds.isEmpty())
			return MakeTextResult("Serialized rig does not match the requested hierarchy.", true);
		QHash<QString, QString> filenames;
		filenames.insert(destination.fileName().toCaseFolded(), QString());
		qint64 totalBytes = 0;
		const QDir project(global::_app->project_folder.QStr());
		const int resourceCount = packageResources.size();
		auto copyFile = [&](const QString& name, QByteArray* contents) -> QString {
			const QString folded = name.toCaseFolded();
			if (filenames.contains(folded))
			{
				if (filenames.value(folded) != name)
					return "Rig resource filenames conflict: " + name;
				if (contents && !RigPackage::Read(stage.filePath(name), 16 * 1024 * 1024, *contents))
					return "Could not read staged rig model: " + name;
				return QString();
			}
			if (filenames.size() > 128)
				return "Rig package has too many files.";
			const QFileInfo source(project.filePath(name));
			if (!source.isFile() || source.isSymLink() || source.size() <= 0 || source.size() > 16 * 1024 * 1024 ||
				source.size() > 64 * 1024 * 1024 - totalBytes)
				return "Rig resource is missing or exceeds export limits: " + name;
			QFile input(source.absoluteFilePath());
			if (!input.open(QIODevice::ReadOnly))
				return "Could not read rig resource: " + name;
			const QByteArray bytes = input.read(source.size() + 1);
			if (bytes.size() != source.size() || !input.atEnd())
				return "Rig resource changed while reading: " + name;
			QFile output(stage.filePath(name));
			if (output.exists() || !output.open(QIODevice::WriteOnly) ||
				output.write(bytes) != bytes.size() || !output.flush())
				return "Could not write rig resource: " + name;
			output.close();
			if (!output.open(QIODevice::ReadOnly) || output.readAll() != bytes)
				return "Rig resource copy verification failed: " + name;
			filenames.insert(folded, name);
			totalBytes += bytes.size();
			if (contents)
				*contents = bytes;
			return QString();
		};
		for (const QJsonValue& value : data["resources"].toArray())
		{
			const QJsonObject resource = value.toObject();
			const QString id = resource["id"].toString();
			const QString name = packageResources.take(id);
			if (name.isEmpty() || name != resource["filename"].toString())
				return MakeTextResult("Rig resource metadata conflicts.", true);
			QByteArray contents;
			const bool model = modelDependencies.contains(id);
			QString error = copyFile(name, model ? &contents : nullptr);
			if (!error.isEmpty())
				return MakeTextResult(error, true);
			if (model)
			{
				const QJsonDocument source = QJsonDocument::fromJson(contents);
				QSet<QString> declared;
				if (!source.isObject() || !RigPackage::ModelImages(source.object(), declared) || declared != modelDependencies.take(id))
					return MakeTextResult("Model texture declarations do not match loaded dependencies.", true);
				for (const QString& dependency : declared)
				{
					error = copyFile(dependency, nullptr);
					if (!error.isEmpty())
						return MakeTextResult(error, true);
				}
			}
		}
		if (!modelDependencies.isEmpty())
			return MakeTextResult("Rig model metadata is incomplete.", true);
		if (!packageResources.isEmpty())
			return MakeTextResult("Rig resource metadata is incomplete.", true);
		if (includeResources)
		{
			const QString error = RigPackage::Write(staged);
			if (!error.isEmpty())
				return MakeTextResult(error, true);
			if (QFileInfo::exists(package.absoluteFilePath()) || !stageParent.rename(stage.path(), package.absoluteFilePath()))
				return MakeTextResult("Could not publish rig package without overwriting an existing directory.", true);
			stage.setAutoRemove(false);
		}
		else if (!QFile::rename(staged, destination.absoluteFilePath()))
			return MakeTextResult("Could not publish rig without overwriting an existing file.", true);
		return MakeJsonResult(QJsonObject{{"saved", true}, {"path", destination.absoluteFilePath()},
			{"timeline_count", nodes.size()}, {"keyframe_count", keyframes}, {"resource_count", resourceCount}});
	}

	QJsonObject McpServer::ToolImportAssetToScene(const QJsonObject& args)
	{
		QString path = args["path"].toString().trimmed();
		if (path.isEmpty() || !QFileInfo::exists(path))
			return MakeTextResult("Asset file does not exist: " + path, true);
		const QString packageError = RigPackage::Validate(path, global::_app->project_folder.QStr());
		if (!packageError.isEmpty())
			return MakeTextResult(packageError, true);

		QSet<IntType> previous = TimelineIds();

		BoolType ok = asset_load(ScopeAny(global::_app->id), StringType(path));

		QJsonArray created;
		if (List* tls = FindList(global::_app->project_timeline_list))
		{
			for (IntType i = 0; i < tls->vec.size(); i++)
			{
				IntType id = tls->vec[i].value.ToInt();
				if (!previous.contains(id))
					if (obj_timeline* tl = ObjTypeOpt(obj_timeline, id))
						created.append(SerializeTimelineSummary(tl));
			}
		}
		tl_update_list(ScopeAny(global::_app->id));
		project_update_counts();

		QJsonObject out;
		out["ok"] = bool(ok);
		out["path"] = path;
		out["created_count"] = created.size();
		out["created_timelines"] = created;
		return MakeJsonResult(out, !ok);
	}

	QJsonObject McpServer::ToolGetAudioWaveform(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "resource_save_id" && it.key() != "offset" && it.key() != "limit")
				return MakeTextResult("Unknown audio waveform argument.", true);
		if (!args["resource_save_id"].isString() || args["resource_save_id"].toString().isEmpty())
			return MakeTextResult("Provide an imported sound resource save_id.", true);
		const VarType found = save_id_find(StringType(args["resource_save_id"].toString()));
		obj_resource* resource = found == null_ ? nullptr : ObjTypeOpt(obj_resource, found.ToInt());
		if (!resource || resource->type != e_res_type_SOUND || !resource->ready || resource->sound_samples <= 0)
			return MakeTextResult("A ready sound resource is required.", true);

		const IntType bucketSamples = sample_rate_ / sample_avg_per_sec;
		const IntType samples = IntType(resource->sound_samples);
		const IntType count = samples / bucketSamples + (samples % bucketSamples != 0);
		if (resource->sound_min_sample.Size() < count || resource->sound_max_sample.Size() < count)
			return MakeTextResult("Sound waveform is not available.", true);

		auto integer = [&](const QString& name, IntType fallback, IntType minimum, IntType maximum, IntType& out) {
			if (!args.contains(name))
			{
				out = fallback;
				return true;
			}
			const QJsonValue v = args[name];
			const double n = v.toDouble();
			if (!v.isDouble() || !std::isfinite(n) || n != std::floor(n) || n < double(minimum) || n > double(maximum))
				return false;
			out = IntType(n);
			return true;
		};
		IntType offset, limit;
		if (!integer("offset", 0, 0, count, offset) || !integer("limit", 256, 1, 1024, limit))
			return MakeTextResult("Invalid waveform offset or limit (1 to 1024).", true);

		const IntType end = offset + std::min(limit, count - offset);
		QJsonArray peaks;
		for (IntType i = offset; i < end; ++i)
			peaks.append(QJsonArray{resource->sound_min_sample.Value(i).ToReal(), resource->sound_max_sample.Value(i).ToReal()});
		return MakeJsonResult(QJsonObject{
			{"resource_save_id", resource->save_id.ToStr().QStr()},
			{"filename", resource->filename.ToStr().QStr()},
			{"sample_rate", qint64(sample_rate_)},
			{"samples", qint64(samples)},
			{"duration_seconds", double(samples) / sample_rate_},
			{"bucket_samples", qint64(bucketSamples)},
			{"bucket_count", qint64(count)},
			{"offset", qint64(offset)},
			{"next_offset", end < count ? QJsonValue(qint64(end)) : QJsonValue(QJsonValue::Null)},
			{"peaks", peaks}
		});
	}


	QJsonObject McpServer::ToolAudioSpatial(const QJsonObject& args, bool apply)
	{
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Pause playback and finish the current editor operation first.", true);
		auto describe = [](obj_timeline* track) {
			const bool enabled = BoolType(track->audio_spatial);
			const VecType native = enabled ? SpatialAudioGains(track) : VecType(1, 0);
			auto* camera = ObjTypeOpt(obj_timeline, global::_app->timeline_camera);
			QJsonObject row{{"save_id", track->save_id.ToStr().QStr()}, {"enabled", enabled},
				{"radius", track->audio_radius.ToReal()}, {"falloff", track->audio_falloff.ToReal()},
				{"gain", native.x}, {"pan", native.y}, {"frame", global::_app->timeline_marker.ToReal()},
				{"camera_save_id", QJsonValue(QJsonValue::Null)}};
			if (camera)
			{
				row["camera_save_id"] = camera->save_id.ToStr().QStr();
				const VecType offset = track->world_pos - camera->world_pos;
				row["distance"] = offset.GetLength();
			}
			return row;
		};
		if (!apply)
		{
			if (args.size() != 1 || !args["save_id"].isString() || args["save_id"].toString().isEmpty())
				return MakeTextResult("Provide an audio track save_id.", true);
			auto* track = FindTimelineByArg(args);
			if (!track || track->type != e_tl_type_AUDIO_TRACK)
				return MakeTextResult("Audio track not found.", true);
			return MakeJsonResult(describe(track));
		}
		const QJsonArray inputs = args["targets"].toArray();
		if (args.size() != 2 || !args["property"].isString() || !args["targets"].isArray() ||
			inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult("Specify one spatial property and 1 to 256 explicit audio tracks.", true);
		const QString property = args["property"].toString();
		StringType field;
		IntType script;
		if (property == "enabled") { field = STR(3413); script = ID_action_tl_audio_spatial; }
		else if (property == "radius") { field = STR(3414); script = ID_action_tl_audio_radius; }
		else if (property == "falloff") { field = STR(3415); script = ID_action_tl_audio_falloff; }
		else return MakeTextResult("Spatial property must be enabled, radius or falloff.", true);
		struct Target
		{
			obj_timeline* track;
			VarType before, after;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		int changed = 0;
		for (const QJsonValue& input : inputs)
		{
			const QJsonObject item = input.toObject();
			if (!input.isObject() || item.size() != 2 || !item["save_id"].isString() || item["save_id"].toString().isEmpty())
				return MakeTextResult("Each target requires save_id and value.", true);
			auto* track = FindTimelineByArg(item);
			if (!track || track->type != e_tl_type_AUDIO_TRACK || track->lock || seen.contains(track->id))
				return MakeTextResult("Choose distinct unlocked audio tracks.", true);
			VarType old = tl_media_get(Scope<obj_timeline>(track->id), field);
			VarType next;
			if (property == "enabled")
			{
				if (!item["value"].isBool())
					return MakeTextResult("Enabled must be boolean.", true);
				next = BoolType(item["value"].toBool());
			}
			else
			{
				const double value = item["value"].toDouble(-1);
				if (!item["value"].isDouble() || !std::isfinite(value) || value < 0.01 ||
					(property == "falloff" && value > 16))
					return MakeTextResult("Radius must be at least 0.01; falloff must be 0.01 to 16.", true);
				next = RealType(value);
			}
			const bool differs = old != next;
			seen.insert(track->id);
			targets.push_back({track, old, next, differs});
			changed += differs;
		}
		if (changed)
		{
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const VarType history = history_save_var_start(app, script, false);
			idVar(history, media_field) = field;
			for (const Target& target : targets)
				if (target.changed)
					history_save_var(ScopeAny(history.ToInt()), target.track->id, target.before, target.after);
			global::history_data = history.ToInt();
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_media_setting(app, field, VarType(), false, script);
			}
			global::_app->project_changed = true;
		}
		QJsonArray results;
		for (const Target& target : targets)
		{
			QJsonObject row = describe(target.track);
			row["changed"] = target.changed;
			results.append(row);
		}
		return MakeJsonResult(QJsonObject{{"property", property}, {"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}

	QJsonObject McpServer::ToolGetAudioTrackMeter(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "frame" && it.key() != "samples")
				return MakeTextResult("Unknown audio meter argument.", true);
		if (!args["save_id"].isString() || args["save_id"].toString().isEmpty())
			return MakeTextResult("Provide an audio track save_id.", true);
		obj_timeline* track = FindTimelineByArg(args);
		if (!track || track->type != e_tl_type_AUDIO_TRACK)
			return MakeTextResult("Audio track not found.", true);
		const double frame = args.contains("frame") ? args["frame"].toDouble(-1) : global::_app->timeline_marker.ToReal();
		const double samples = args.contains("samples") ? args["samples"].toDouble(-1) : 1024;
		if ((args.contains("frame") && !args["frame"].isDouble()) || !std::isfinite(frame) || frame < 0 ||
			(args.contains("samples") && !args["samples"].isDouble()) || !std::isfinite(samples) ||
			samples != std::floor(samples) || samples < 1 || samples > 4096)
			return MakeTextResult("Require nonnegative frame and 1 to 4096 output samples.", true);
		AudioTrackMeter meter;
		if (!MeasureAudioTrack(track->id, frame, int(samples), meter))
			return MakeTextResult("Audio meter window could not be evaluated (maximum 128 overlapping clips).", true);
		return MakeJsonResult(QJsonObject{{"save_id", track->save_id.ToStr().QStr()}, {"frame", frame},
			{"first_sample", qint64(meter.firstSample)}, {"samples", int(samples)}, {"sample_rate", qint64(sample_rate_)},
			{"hidden", bool(track->hide)}, {"spatial", bool(track->audio_spatial)}, {"stage", "pre_spatial"},
			{"active_clips", meter.activeClips}, {"unresolved_clips", meter.unresolvedClips},
			{"clipping_events", meter.clippingEvents},
			{"peak", QJsonArray{meter.peak[0], meter.peak[1]}}, {"rms", QJsonArray{meter.rms[0], meter.rms[1]}}});
	}

	QJsonObject McpServer::ToolTimelineMarkers(const QJsonObject& args)
	{
		const QString action = args["action"].toString();
		if (action != "list" && action != "create" && action != "move" && action != "edit" && action != "delete")
			return MakeTextResult("Choose list, create, move, edit or delete.", true);
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
		{
			const QString& key = it.key();
			if (key == "action")
				continue;
			if ((action == "list" && (key == "offset" || key == "limit")) ||
				(action == "create" && (key == "frame" || key == "name" || key == "color_index")) ||
				(action == "move" && (key == "marker_save_id" || key == "frame")) ||
				(action == "edit" && (key == "marker_save_id" || key == "name" || key == "color_index")) ||
				(action == "delete" && key == "marker_save_id"))
				continue;
			return MakeTextResult("Unexpected argument for marker action.", true);
		}
		auto* app = global::_app;
		const double tempo = app->project_tempo.ToReal();
		if (!(tempo > 0) || !std::isfinite(tempo))
			return MakeTextResult("Project tempo is unavailable.", true);
		const IntType colors = idArr(app->setting_theme, accent_list).Size();
		auto row = [&](obj_marker* marker) {
			return QJsonObject{{"marker_save_id", marker->save_id.ToStr().QStr()},
				{"frame", marker->pos.ToReal()}, {"time_seconds", marker->pos.ToReal() / tempo},
				{"name", marker->name.ToStr().QStr()}, {"color_index", qint64(marker->color.ToInt())}};
		};
		if (action == "list")
		{
			int offset = 0, limit = 128;
			auto pageValue = [&](const char* key, int low, int high, int& out) {
				if (!args.contains(key))
					return true;
				const double value = args[key].toDouble(-1);
				if (!args[key].isDouble() || !std::isfinite(value) || std::floor(value) != value || value < low || value > high)
					return false;
				out = int(value);
				return true;
			};
			if (!pageValue("offset", 0, std::numeric_limits<int>::max(), offset) || !pageValue("limit", 1, 256, limit))
				return MakeTextResult("Invalid marker page.", true);
			QJsonArray items;
			qint64 total = 0;
			if (List* markers = FindList(app->timeline_marker_list))
				for (const auto& entry : markers->vec)
					if (obj_marker* marker = ObjTypeOpt(obj_marker, entry.value.ToInt()))
						if (total++ >= offset && items.size() < limit)
							items.append(row(marker));
			const qint64 next = qint64(offset) + items.size();
			return MakeJsonResult(QJsonObject{{"markers", items}, {"count", items.size()}, {"project_tempo", tempo},
				{"color_count", qint64(colors)}, {"page", QJsonObject{{"offset", offset}, {"limit", limit},
					{"total", total}, {"next_offset", next < total ? QJsonValue(next) : QJsonValue(QJsonValue::Null)}}}});
		}
		if (!ClipEditorIdle() || load_active() || app->popup_current != null_)
			return MakeTextResult("Finish the current editor operation before changing cues.", true);
		obj_marker* marker = nullptr;
		if (action != "create")
		{
			if (!args["marker_save_id"].isString() || args["marker_save_id"].toString().isEmpty())
				return MakeTextResult("Provide marker_save_id.", true);
			const VarType found = save_id_find(StringType(args["marker_save_id"].toString()));
			marker = found == null_ ? nullptr : ObjTypeOpt(obj_marker, found.ToInt());
			if (!marker)
				return MakeTextResult("Native marker not found.", true);
		}
		RealType frame = 0;
		if ((action == "create" || action == "move") && !ReadFrame(args, frame, true))
			return MakeTextResult("Cue frame must be a nonnegative integer.", true);
		QString name = marker ? marker->name.ToStr().QStr() : QString();
		if (args.contains("name"))
		{
			name = args["name"].toString();
			if (!args["name"].isString() || name.isEmpty() || name.size() > 256)
				return MakeTextResult("Marker name must contain 1 to 256 characters.", true);
		}
		IntType color = marker ? marker->color.ToInt() : IntType(0);
		if (args.contains("color_index"))
		{
			const double value = args["color_index"].toDouble(-1);
			if (!args["color_index"].isDouble() || !std::isfinite(value) || std::floor(value) != value || value < 0 || value >= colors)
				return MakeTextResult("Marker color index is outside the native palette.", true);
			color = IntType(value);
		}
		ScopeAny scope(app->id);
		bool changed = true;
		if (action == "create")
		{
			if (name.isEmpty())
				return MakeTextResult("Provide a cue name.", true);
			marker = ObjTypeOpt(obj_marker, action_tl_marker_new(scope, RealType(frame), StringType(name), color, false));
			if (!marker)
				return MakeTextResult("Could not create native marker.", true);
		}
		else if (action == "delete")
		{
			const QJsonObject previous = row(marker);
			QScopedValueRollback<VarType> menuItem(global::list_item_value, VarType(marker->id));
			action_tl_marker_delete(scope);
			return MakeJsonResult(QJsonObject{{"changed", true}, {"deleted", previous}});
		}
		else
		{
			QScopedValueRollback<VarType> edit(app->timeline_marker_edit, VarType(marker->id));
			if (action == "move")
			{
				changed = marker->pos.ToReal() != frame;
				if (changed)
				{
					QScopedValueRollback<VarType> previous(marker->edit_pos, marker->pos);
					marker->pos = frame;
					action_tl_marker_pos(scope);
				}
			}
			else
			{
				if (!args.contains("name") && !args.contains("color_index"))
					return MakeTextResult("Provide a cue name or color.", true);
				changed = marker->name.ToStr().QStr() != name || marker->color.ToInt() != color;
				if (changed)
					action_tl_marker_edit(scope, StringType(name), color, true);
			}
		}
		QJsonObject result = row(marker);
		result["changed"] = changed;
		return MakeJsonResult(result);
	}

	QJsonObject McpServer::ToolListAudioClips(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "start_frame" && it.key() != "end_frame" &&
				it.key() != "offset" && it.key() != "limit")
				return MakeTextResult("Unknown audio clip query argument.", true);
		obj_timeline* selected = nullptr;
		if (args.contains("save_id"))
		{
			if (!args["save_id"].isString() || args["save_id"].toString().isEmpty())
				return MakeTextResult("Invalid audio track save_id.", true);
			selected = FindTimelineByArg(args);
			if (!selected || selected->type != e_tl_type_AUDIO_TRACK)
				return MakeTextResult("Audio track not found.", true);
		}
		const bool ranged = args.contains("start_frame") || args.contains("end_frame");
		const double start = args["start_frame"].toDouble(-1);
		const double end = args["end_frame"].toDouble(-1);
		if (ranged && (!args["start_frame"].isDouble() || !args["end_frame"].isDouble() ||
			!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start))
			return MakeTextResult("Provide a finite nonnegative half-open frame interval.", true);
		int offset = 0, limit = 128;
		auto readPage = [&](const char* key, int minimum, int maximum, int& value) {
			if (!args.contains(key))
				return true;
			const double n = args[key].toDouble(-1);
			if (!args[key].isDouble() || !std::isfinite(n) || n != std::floor(n) || n < minimum || n > maximum)
				return false;
			value = int(n);
			return true;
		};
		if (!readPage("offset", 0, std::numeric_limits<int>::max(), offset) || !readPage("limit", 1, 256, limit))
			return MakeTextResult("offset must be nonnegative and limit must be 1 to 256.", true);
		const double tempo = global::_app->project_tempo.ToReal();
		if (!(tempo > 0) || !std::isfinite(tempo))
			return MakeTextResult("Project tempo is unavailable.", true);
		QJsonArray clips;
		qint64 total = 0;
		auto visit = [&](obj_timeline* track) {
			if (!track || track->type != e_tl_type_AUDIO_TRACK || !track->animated)
				return;
			List* keys = FindList(track->keyframe_list);
			if (!keys)
				return;
			for (const auto& entry : keys->vec)
			{
				obj_keyframe* key = ObjTypeOpt(obj_keyframe, entry.value.ToInt());
				if (!key)
					continue;
				const double frame = key->position.ToReal();
				const VarType sourceId = key->value.Value(e_value_SOUND_OBJ);
				obj_resource* source = sourceId == null_ ? nullptr : ObjTypeOpt(obj_resource, sourceId.ToInt());
				if (source && source->type != e_res_type_SOUND)
					source = nullptr;
				const bool ready = source && source->ready && source->sound_samples > 0;
				const double length = ready ? tl_keyframe_length(key->id) : 0;
				const bool resolved = ready && std::isfinite(length) && length > 0 && std::isfinite(frame + length);
				if (ranged && (frame >= end || (resolved ? frame + length <= start : frame < start)))
					continue;
				if (total++ < offset || clips.size() >= limit)
					continue;
				QJsonObject row{
					{"save_id", track->save_id.ToStr().QStr()}, {"track_name", track->name.ToStr().QStr()},
					{"frame", frame}, {"hidden", bool(track->hide)}, {"locked", bool(track->lock)},
					{"source_ready", ready}, {"timing_resolved", resolved},
					{"resource_save_id", source ? QJsonValue(source->save_id.ToStr().QStr()) : QJsonValue(QJsonValue::Null)},
					{"filename", source ? QJsonValue(source->filename.ToStr().QStr()) : QJsonValue(QJsonValue::Null)},
					{"volume", key->value.Value(e_value_SOUND_VOLUME).ToReal()},
					{"pitch", key->value.Value(e_value_SOUND_PITCH).ToReal()},
					{"trim_start_seconds", key->value.Value(e_value_SOUND_START).ToReal()},
					{"tail_adjustment_seconds", key->value.Value(e_value_SOUND_END).ToReal()},
					{"loop", key->value.Value(e_value_SOUND_END) > IntType(0)},
					{"source_duration_seconds", ready ? QJsonValue(double(source->sound_samples) / sample_rate_) : QJsonValue(QJsonValue::Null)},
					{"duration_frames", resolved ? QJsonValue(length) : QJsonValue(QJsonValue::Null)},
					{"duration_seconds", resolved ? QJsonValue(length / tempo) : QJsonValue(QJsonValue::Null)},
					{"end_frame", resolved ? QJsonValue(frame + length) : QJsonValue(QJsonValue::Null)}
				};
				clips.append(row);
			}
		};
		if (selected)
			visit(selected);
		else if (List* timelines = FindList(global::_app->project_timeline_list))
			for (const auto& entry : timelines->vec)
				visit(ObjTypeOpt(obj_timeline, entry.value.ToInt()));
		const qint64 next = qint64(offset) + clips.size();
		return MakeJsonResult(QJsonObject{{"clips", clips}, {"count", clips.size()}, {"project_tempo", tempo},
			{"page", QJsonObject{{"offset", offset}, {"limit", limit}, {"total", total},
				{"next_offset", next < total ? QJsonValue(next) : QJsonValue(QJsonValue::Null)}}}});
	}

	QJsonObject McpServer::ToolSetAudioClipGains(const QJsonObject& args)
	{
		if (global::_app->timeline_playing || global::frame_inline_target != null_ ||
			global::_app->window_state != "" || load_active())
			return MakeTextResult("Pause playback and finish the current editor operation first.", true);
		const QJsonArray inputs = args["targets"].toArray();
		if (args.size() != 1 || !args["targets"].isArray() || inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 audio clips.", true);

		struct Target
		{
			obj_timeline* timeline;
			obj_keyframe* key;
			double gain;
			bool changed;
		};
		QVector<Target> targets;
		QSet<IntType> seen, changedTracks;
		for (const QJsonValue& input : inputs)
		{
			const QJsonObject item = input.toObject();
			RealType frame;
			const double gain = item["volume"].toDouble(-1);
			if (!input.isObject() || item.size() != 3 || !item["save_id"].isString() || item["save_id"].toString().isEmpty() ||
				!ReadFrame(item, frame, true) || !item["volume"].isDouble() || !std::isfinite(gain) || gain < 0 || gain > 1)
				return MakeTextResult("Each target requires save_id, existing frame and volume 0 to 1.", true);
			obj_timeline* track = FindTimelineByArg(item);
			if (!track || track->type != e_tl_type_AUDIO_TRACK || !track->animated || track->lock)
				return MakeTextResult("An unlocked animated audio track is required.", true);
			obj_keyframe* key = FindKeyframe(track, frame);
			if (!key || seen.contains(key->id))
				return MakeTextResult("Audio keyframe is missing or duplicated.", true);
			const VarType sourceId = key->value.Value(e_value_SOUND_OBJ);
			obj_resource* source = sourceId == null_ ? nullptr : ObjTypeOpt(obj_resource, sourceId.ToInt());
			if (!source || source->type != e_res_type_SOUND || !source->ready || !(source->sound_samples > 0))
				return MakeTextResult("Each clip requires a ready sound resource.", true);
			seen.insert(key->id);
			const bool changed = key->value.Value(e_value_SOUND_VOLUME).ToReal() != gain;
			targets.push_back({track, key, gain, changed});
			if (changed)
				changedTracks.insert(track->id);
		}

		int changed = 0;
		if (!changedTracks.isEmpty())
		{
			struct TargetMap
			{
				IntType id = ds_map_create();
				~TargetMap() { ds_map_destroy(id); }
			} map;
			for (const Target& target : targets)
			{
				if (!target.changed)
					continue;
				DsMap(map.id)[target.timeline->id] = target.timeline->value.Value(e_value_SOUND_VOLUME);
				DsMap(map.id)[target.key->id] = RealType(target.gain);
				++changed;
			}

			struct Selection
			{
				struct Track { obj_timeline* timeline; BoolType selected; VarType key, count; };
				struct Key { obj_keyframe* key; BoolType selected; };
				QVector<Track> tracks;
				QVector<Key> keys;
				VarType marker = global::_app->timeline_marker;
				bool restored = false;
				void restore()
				{
					if (restored)
						return;
					for (const Track& entry : tracks)
					{
						entry.timeline->selected = entry.selected;
						entry.timeline->keyframe_select = entry.key;
						entry.timeline->keyframe_select_amount = entry.count;
					}
					for (const Key& entry : keys)
						entry.key->selected = entry.selected;
					global::_app->timeline_marker = marker;
					restored = true;
				}
				~Selection() { restore(); }
			} selection;
			withAll (obj_timeline, global::_app->id)
			{
				if (self->selected || changedTracks.contains(self->id))
					selection.tracks.push_back({ObjTypeOpt(obj_timeline, self->id),
						BoolType(self->selected), self->keyframe_select, self->keyframe_select_amount});
			}
			withAll (obj_keyframe, global::_app->id)
			{
				if (self->selected || seen.contains(self->id))
					selection.keys.push_back({ObjTypeOpt(obj_keyframe, self->id), BoolType(self->selected)});
			}
			for (const auto& entry : selection.tracks)
			{
				entry.timeline->selected = false;
				entry.timeline->keyframe_select = null_;
				entry.timeline->keyframe_select_amount = IntType(0);
			}
			for (const auto& entry : selection.keys)
				entry.key->selected = false;
			for (const Target& target : targets)
			{
				if (!target.changed)
					continue;
				target.timeline->selected = true;
				target.timeline->keyframe_select = target.key->id;
				target.timeline->keyframe_select_amount++;
				target.key->selected = true;
			}

			ScopeAny app(global::_app->id);
			tl_value_set_start(app, null_, false);
			tl_value_set(app, e_value_SOUND_VOLUME, IntType(0), false, false, map.id);
			{
				QScopedValueRollback<decltype(global::_app->timeline_record_keyframes)>
					record(global::_app->timeline_record_keyframes, false);
				tl_value_set_done();
			}
			selection.restore();
			for (IntType track : changedTracks)
				tl_update_values(ScopeAny(track));
			app_update_tl_edit(app);
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonArray results;
		for (const Target& target : targets)
			results.append(QJsonObject{{"save_id", target.timeline->save_id.ToStr().QStr()},
				{"frame", target.key->position.ToReal()}, {"volume", target.key->value.Value(e_value_SOUND_VOLUME).ToReal()},
				{"changed", target.changed}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}


	QJsonObject McpServer::ToolSetAudioClipRanges(const QJsonObject& args)
	{
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Pause playback and finish the current editor operation first.", true);
		const QJsonArray inputs = args["targets"].toArray();
		if (args.size() != 1 || !args["targets"].isArray() || inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult("Provide 1 to 256 existing audio clip ranges.", true);
		const IntType channels[]{e_value_SOUND_START, e_value_SOUND_END};
		const double tempo = global::_app->project_tempo.ToReal();
		struct Target
		{
			obj_timeline* track;
			obj_keyframe* key;
			IntType index;
			std::array<VarType, 2> before, after;
			bool changed = false;
		};
		QVector<Target> targets;
		QSet<IntType> seen;
		std::array<bool, 2> changedChannels{};
		int changed = 0;
		for (const QJsonValue& input : inputs)
		{
			const QJsonObject item = input.toObject();
			for (auto it = item.constBegin(); it != item.constEnd(); ++it)
				if (it.key() != "save_id" && it.key() != "frame" && it.key() != "trim_start_seconds" &&
					it.key() != "tail_adjustment_seconds" && it.key() != "duration_seconds")
					return MakeTextResult("Unknown audio range argument: " + it.key(), true);
			RealType frame;
			if (!input.isObject() || !item["save_id"].isString() || item["save_id"].toString().isEmpty() ||
				!ReadFrame(item, frame, true) || item.size() < 3 ||
				(item.contains("tail_adjustment_seconds") && item.contains("duration_seconds")))
				return MakeTextResult("Each target requires save_id, frame and a trim, tail or duration.", true);
			obj_timeline* track = FindTimelineByArg(item);
			if (!track || track->type != e_tl_type_AUDIO_TRACK || !track->animated || track->lock)
				return MakeTextResult("An unlocked animated audio track is required.", true);
			obj_keyframe* key = FindKeyframe(track, frame);
			if (!key || seen.contains(key->id))
				return MakeTextResult("Audio keyframe is missing or duplicated.", true);
			const IntType index = ds_list_find_index(track->keyframe_list, key->id);
			const VarType sourceId = key->value.Value(e_value_SOUND_OBJ);
			obj_resource* source = sourceId == null_ ? nullptr : ObjTypeOpt(obj_resource, sourceId.ToInt());
			if (index < 0 || !source || source->type != e_res_type_SOUND || !source->ready || !(source->sound_samples > 0))
				return MakeTextResult("Each clip requires an existing native keyframe and ready sound resource.", true);
			const double pitch = key->value.Value(e_value_SOUND_PITCH).ToReal();
			const double sourceSeconds = source->sound_samples / sample_rate_;
			double trim = key->value.Value(channels[0]).ToReal();
			double tail = key->value.Value(channels[1]).ToReal();
			auto number = [&](const QString& name, double& value) {
				if (item.contains(name))
				{
					if (!item[name].isDouble())
						return false;
					value = item[name].toDouble();
				}
				return std::isfinite(value);
			};
			if (!number("trim_start_seconds", trim) || trim < 0 ||
				!number("tail_adjustment_seconds", tail) || !std::isfinite(pitch) || pitch < 0.5 || pitch > 2)
				return MakeTextResult("Require finite native clip timing and nonnegative trim.", true);
			if (item.contains("duration_seconds"))
			{
				double duration = 0;
				if (!number("duration_seconds", duration) || !(duration > 0))
					return MakeTextResult("duration_seconds must be positive.", true);
				tail = duration - sourceSeconds / pitch + trim;
			}
			const double duration = sourceSeconds / pitch + tail - trim;
			if (!std::isfinite(tail) || !std::isfinite(duration) || !(duration > 0) ||
				!(tempo > 0) || !std::isfinite(frame + duration * tempo))
				return MakeTextResult("Audio settings must leave a positive finite clip duration.", true);
			Target target{track, key, index,
				{key->value.Value(channels[0]), key->value.Value(channels[1])},
				{RealType(trim), RealType(tail)}, false};
			for (int n = 0; n < 2; ++n)
			{
				if (tl_value_clamp_constraint(ScopeAny(track->id), channels[n],
					tl_value_clamp(channels[n], target.after[n])).ToReal() != target.after[n].ToReal())
					return MakeTextResult("Audio range is outside native value limits.", true);
				if (target.before[n].ToReal() != target.after[n].ToReal())
				{
					target.changed = true;
					changedChannels[n] = true;
				}
			}
			seen.insert(key->id);
			changed += target.changed;
			targets.push_back(std::move(target));
		}
		if (changed)
		{
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_tl_value_set);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->par_script = ID_tl_value_set;
			history->tl_set_amount = 0;
			history->kf_add_amount = 0;
			history->kf_set_amount = changed;
			ArrType vids;
			for (int n = 0; n < 2; ++n)
				if (changedChannels[n])
					vids.Append(channels[n]);
			history->value = vids;
			history->par_set_amount = vids.Size();
			history->par_set_n = vids.Size();
			for (const Target& target : targets)
			{
				if (!target.changed)
					continue;
				history->kf_set_tl_save_id.Append(save_id_get(target.track->id));
				history->kf_set_index.Append(target.index);
				history->kf_set_created.Append(false);
				ArrType previous, next;
				for (int n = 0; n < 2; ++n)
					if (changedChannels[n])
					{
						previous.Append(target.before[n]);
						next.Append(target.after[n]);
					}
				history->kf_set_old_value.Append(previous);
				history->kf_set_new_value.Append(next);
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				tl_value_set(app);
			}
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonArray results;
		for (const Target& target : targets)
		{
			const double length = tl_keyframe_length(target.key->id);
			results.append(QJsonObject{{"save_id", target.track->save_id.ToStr().QStr()},
				{"frame", target.key->position.ToReal()}, {"changed", target.changed},
				{"trim_start_seconds", target.key->value.Value(channels[0]).ToReal()},
				{"tail_adjustment_seconds", target.key->value.Value(channels[1]).ToReal()},
				{"duration_frames", length}, {"duration_seconds", length / tempo},
				{"end_frame", target.key->position.ToReal() + length}});
		}
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}


	QJsonObject McpServer::ToolMoveAudioClips(const QJsonObject& args)
	{
		return ToolMoveExistingKeys(args, true);
	}

	QJsonObject McpServer::ToolRetimeKeyframes(const QJsonObject& args)
	{
		const double pivot = args["pivot"].toDouble(-1), factor = args["factor"].toDouble(0);
		const QJsonArray inputs = args["targets"].toArray();
		if (args.size() != 3 || !args["pivot"].isDouble() || !ValidKeyframeFrame(pivot) ||
			!args["factor"].isDouble() || !std::isfinite(factor) || factor <= 0 ||
			!args["targets"].isArray() || inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult("Provide a valid pivot, positive factor and 1 to 256 existing keyframes.", true);
		QJsonArray targets;
		for (const auto& input : inputs)
		{
			QJsonObject item = input.toObject();
			RealType frame;
			if (!input.isObject() || item.size() != 2 || !item["save_id"].isString() || !ReadFrame(item, frame, true))
				return MakeTextResult("Each target requires save_id and frame.", true);
			const double destination = std::round(pivot + (frame - pivot) * factor);
			if (!ValidKeyframeFrame(destination))
				return MakeTextResult("Retimed frame is out of range.", true);
			item["new_frame"] = destination;
			targets.append(item);
		}
		return ToolMoveExistingKeys(QJsonObject{{"targets", targets}}, false);
	}

	QJsonObject McpServer::ToolMoveExistingKeys(const QJsonObject& args, bool audioOnly)
	{
		if (!ClipEditorIdle() || load_active())
			return MakeTextResult("Pause playback and finish the current editor operation first.", true);
		const QJsonArray inputs = args["targets"].toArray();
		if (args.size() != 1 || !args["targets"].isArray() || inputs.isEmpty() || inputs.size() > MaxKeyframeBatch)
			return MakeTextResult(audioOnly ? "Provide 1 to 256 existing audio clips." : "Provide 1 to 256 existing keyframes.", true);
		struct Target
		{
			obj_timeline* track;
			obj_keyframe* key;
			RealType from, to;
			IntType oldIndex = -1, newIndex = -1;
		};
		QVector<Target> targets;
		QHash<IntType, int> byKey;
		QSet<IntType> trackIds;
		for (const QJsonValue& input : inputs)
		{
			const QJsonObject item = input.toObject();
			RealType from;
			const double to = item["new_frame"].toDouble(-1);
			if (!input.isObject() || item.size() != 3 || !item["save_id"].isString() ||
				item["save_id"].toString().isEmpty() || !ReadFrame(item, from, true) ||
				!item["new_frame"].isDouble() || !ValidKeyframeFrame(to))
				return MakeTextResult("Each target requires save_id, frame and valid new_frame.", true);
			obj_timeline* track = FindTimelineByArg(item);
			if (!track || (track->type == e_tl_type_AUDIO_TRACK) != audioOnly || !track->animated || track->lock)
				return MakeTextResult(audioOnly ? "An unlocked animated audio track is required." :
					"An unlocked animated non-audio timeline is required.", true);
			obj_keyframe* key = FindKeyframe(track, from);
			if (!key || byKey.contains(key->id))
				return MakeTextResult(audioOnly ? "Audio keyframe is missing or duplicated." : "Keyframe is missing or duplicated.", true);
			if (audioOnly)
			{
				const VarType sourceId = key->value.Value(e_value_SOUND_OBJ);
				obj_resource* source = sourceId == null_ ? nullptr : ObjTypeOpt(obj_resource, sourceId.ToInt());
				if (!source || source->type != e_res_type_SOUND || !source->ready || !(source->sound_samples > 0))
					return MakeTextResult("Each clip requires a ready sound resource.", true);
			}
			byKey.insert(key->id, targets.size());
			trackIds.insert(track->id);
			targets.push_back({track, key, from, to});
		}
		for (IntType id : trackIds)
		{
			auto* track = ObjTypeOpt(obj_timeline, id);
			List* keys = FindList(track->keyframe_list);
			if (!keys)
				return MakeTextResult(audioOnly ? "Audio track has no native keyframe list." : "Timeline has no native keyframe list.", true);
			QVector<QPair<RealType, IntType>> order;
			order.reserve(keys->vec.size());
			for (IntType n = 0; n < keys->vec.size(); ++n)
			{
				auto* key = ObjTypeOpt(obj_keyframe, keys->vec[n].value.ToInt());
				if (!key || !std::isfinite(key->position.ToReal()))
					return MakeTextResult(audioOnly ? "Invalid native audio keyframe." : "Invalid native keyframe.", true);
				const auto found = byKey.constFind(key->id);
				if (found != byKey.constEnd())
				{
					Target& target = targets[found.value()];
					target.oldIndex = n;
					order.append(qMakePair(target.to, key->id));
				}
				else
					order.append(qMakePair(key->position.ToReal(), key->id));
			}
			std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			for (IntType n = 0; n < order.size(); ++n)
			{
				if (n > 0 && order[n - 1].first == order[n].first)
					return MakeTextResult(audioOnly ? "Audio clip destination is occupied or duplicated." : "Keyframe destination is occupied or duplicated.", true);
				const auto found = byKey.constFind(order[n].second);
				if (found != byKey.constEnd())
					targets[found.value()].newIndex = n;
			}
		}
		int changed = 0;
		for (const Target& target : targets)
		{
			if (target.oldIndex < 0 || target.newIndex < 0)
				return MakeTextResult(audioOnly ? "Audio keyframe is not in the native timeline list." : "Keyframe is not in the native timeline list.", true);
			changed += target.from != target.to;
		}
		if (changed)
		{
			ScopeAny app(global::_app->id);
			QScopedValueRollback<BoolType> separate(global::history_separate, true);
			const IntType historyId = history_set(app, ID_action_tl_keyframes_move_done);
			auto* history = static_cast<obj_history*>(Obj(historyId));
			history->kf_move_amount = changed;
			for (const Target& target : targets)
			{
				if (target.from == target.to)
					continue;
				history->kf_move_tl_save_id.Append(save_id_get(target.track->id));
				history->kf_move_old_index.Append(target.oldIndex);
				history->kf_move_new_index.Append(target.newIndex);
				history->kf_move_old_pos.Append(target.from);
				history->kf_move_new_pos.Append(target.to);
			}
			global::history_data = historyId;
			{
				QScopedValueRollback<BoolType> redo(global::history_redo, true);
				action_tl_keyframes_move_done(app);
			}
			for (IntType id : trackIds)
				tl_update_values(ScopeAny(id));
			tl_update_matrix(app);
			app_update_tl_edit(app);
			global::_app->project_changed = true;
			view_changed();
		}
		QJsonArray results;
		for (const Target& target : targets)
			results.append(QJsonObject{{"save_id", target.track->save_id.ToStr().QStr()},
				{"frame", target.from}, {"new_frame", target.key->position.ToReal()},
				{"changed", target.from != target.to}});
		return MakeJsonResult(QJsonObject{{"changed", changed}, {"undo_grouped", true}, {"targets", results}});
	}

	QJsonObject McpServer::ToolConfigureAudioClip(const QJsonObject& args)
	{
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "save_id" && it.key() != "frame" && it.key() != "resource_save_id" &&
				it.key() != "volume" && it.key() != "pitch" && it.key() != "trim_start_seconds" &&
				it.key() != "tail_adjustment_seconds" && it.key() != "duration_seconds")
				return MakeTextResult("Unknown audio clip argument.", true);
		if (!args["save_id"].isString() || args["save_id"].toString().isEmpty())
			return MakeTextResult("Provide an audio track save_id.", true);
		RealType frame;
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || tl->type != e_tl_type_AUDIO_TRACK || !tl->animated || !ReadFrame(args, frame, true))
			return MakeTextResult("An existing animated audio track keyframe is required.", true);
		obj_keyframe* kf = FindKeyframe(tl, frame);
		if (!kf)
			return MakeTextResult("Audio keyframe not found.", true);

		const bool edit = args.size() > 2;
		if (edit && (tl->lock || global::_app->timeline_playing || global::frame_inline_target != null_ ||
			global::_app->window_state != "" || load_active()))
			return MakeTextResult("Pause playback and finish the current editor operation before editing audio.", true);
		if (args.contains("duration_seconds") && args.contains("tail_adjustment_seconds"))
			return MakeTextResult("Provide duration_seconds or tail_adjustment_seconds, not both.", true);

		VarType resourceId = kf->value.Value(e_value_SOUND_OBJ);
		if (args.contains("resource_save_id"))
		{
			if (!args["resource_save_id"].isString() || args["resource_save_id"].toString().isEmpty())
				return MakeTextResult("resource_save_id must identify a ready sound.", true);
			resourceId = save_id_find(StringType(args["resource_save_id"].toString()));
		}
		obj_resource* resource = resourceId == null_ ? nullptr : ObjTypeOpt(obj_resource, resourceId.ToInt());
		if (!resource || resource->type != e_res_type_SOUND || !resource->ready || !(resource->sound_samples > 0))
			return MakeTextResult("An imported, ready sound resource is required.", true);

		const double sourceSeconds = resource->sound_samples / sample_rate_;
		double volume = kf->value.Value(e_value_SOUND_VOLUME).ToReal();
		double pitch = kf->value.Value(e_value_SOUND_PITCH).ToReal();
		double trim = kf->value.Value(e_value_SOUND_START).ToReal();
		double tail = kf->value.Value(e_value_SOUND_END).ToReal();
		auto number = [&](const QString& key, double& out) {
			if (!args.contains(key))
				return true;
			if (!args[key].isDouble() || !std::isfinite(args[key].toDouble()))
				return false;
			out = args[key].toDouble();
			return true;
		};
		if (!number("volume", volume) || !number("pitch", pitch) || !number("trim_start_seconds", trim) ||
			!number("tail_adjustment_seconds", tail) || !std::isfinite(volume) || !std::isfinite(pitch) ||
			!std::isfinite(trim) || !std::isfinite(tail) || volume < 0 || volume > 1 ||
			pitch < 0.5 || pitch > 2 || trim < 0)
			return MakeTextResult("Require finite volume 0..1, pitch 0.5..2 and nonnegative trim.", true);
		if (args.contains("duration_seconds"))
		{
			double duration = 0;
			if (!number("duration_seconds", duration) || !(duration > 0))
				return MakeTextResult("duration_seconds must be positive.", true);
			tail = duration - sourceSeconds / pitch + trim;
		}
		const double duration = sourceSeconds / pitch + tail - trim;
		const double tempo = global::_app->project_tempo.ToReal();
		if (!std::isfinite(tail) || !std::isfinite(duration) || !(duration > 0) ||
			!(tempo > 0) || !std::isfinite(frame + duration * tempo))
			return MakeTextResult("Audio settings must leave a positive finite clip duration.", true);

		QList<QPair<IntType, VarType>> edits;
		auto append = [&](IntType id, const VarType& value) {
			if (kf->value.Value(id) != value)
				edits.append(qMakePair(id, value));
		};
		if (edit)
		{
			append(e_value_SOUND_OBJ, resourceId);
			append(e_value_SOUND_VOLUME, RealType(volume));
			append(e_value_SOUND_PITCH, RealType(pitch));
			append(e_value_SOUND_START, RealType(trim));
			append(e_value_SOUND_END, RealType(tail));
		}
		const bool changed = !edits.isEmpty();
		if (changed)
		{
			if (!ApplyTimelineEdits(tl, frame, true, edits))
				return MakeTextResult("Could not edit audio keyframe.", true);
			kf = FindKeyframe(tl, frame);
			if (!kf)
				return MakeTextResult("Could not resolve audio keyframe.", true);
		}
		const double length = tl_keyframe_length(kf->id);
		return MakeJsonResult(QJsonObject{
			{"save_id", tl->save_id.ToStr().QStr()}, {"frame", frame}, {"changed", changed},
			{"resource_save_id", resource->save_id.ToStr().QStr()},
			{"source_duration_seconds", sourceSeconds},
			{"volume", kf->value.Value(e_value_SOUND_VOLUME).ToReal()},
			{"pitch", kf->value.Value(e_value_SOUND_PITCH).ToReal()},
			{"trim_start_seconds", kf->value.Value(e_value_SOUND_START).ToReal()},
			{"tail_adjustment_seconds", kf->value.Value(e_value_SOUND_END).ToReal()},
			{"loop", kf->value.Value(e_value_SOUND_END) > IntType(0)},
			{"duration_seconds", length / tempo}, {"duration_frames", length}, {"end_frame", frame + length}
		});
	}

	QJsonObject McpServer::ToolBindResource(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Target timeline not found.", true);

		QString rsid = args["resource_save_id"].toString().trimmed();
		VarType resFound = save_id_find(StringType(rsid));
		obj_resource* res = (resFound != null_) ? ObjTypeOpt(obj_resource, resFound.ToInt()) : nullptr;
		if (!res)
			return MakeTextResult("Resource not found: " + rsid, true);

		QString slot = args["slot"].toString().trimmed().toLower();
		bool changed = true;
		bool nativeShapeBinding = false;
		if (slot == "sound" || slot == "audio")
		{
			if (tl->type != e_tl_type_AUDIO_TRACK || res->type != e_res_type_SOUND)
				return MakeTextResult("Sound binding requires an audio track and a sound resource.", true);
			RealType frame;
			if (!ReadFrame(args, frame))
				return MakeTextResult("frame must be a nonnegative integer.", true);
			QJsonObject edit;
			edit["save_id"] = tl->save_id.ToStr().QStr();
			edit["frame"] = frame;
			edit["values"] = QJsonObject{{"sound_obj", rsid}};
			QJsonObject result = ToolSetTimelineValues(edit);
			if (result["isError"].toBool())
				return result;
		}
		else if (slot == "font" && tl->type == e_tl_type_TEXT && !tl->has_temp && tl->part_of == null_)
		{
			if (!font_exists(res->font))
				return MakeTextResult("Font binding requires a font resource.", true);
			tl->text_font = res->id;
		}
		else
		{
			obj_template* tmp = (tl->temp != null_) ? ObjTypeOpt(obj_template, tl->temp.ToInt()) : nullptr;
			if (!tmp)
				return MakeTextResult("Timeline has no template to bind resource to.", true);

			if (slot == "skin" || slot == "model_tex")
				tmp->model_tex = res->id;
			else if (slot == "texture" || slot == "shape_tex" || slot == "material" || slot == "normal")
			{
				if (!type_is_shape(tmp->type) || res->texture <= 0)
					return MakeTextResult("Shape binding requires a shape template and a texture resource.", true);
				const VarType current = slot == "material" ? VarType(tmp->shape_tex_material) :
					slot == "normal" ? VarType(tmp->shape_tex_normal) : VarType(tmp->shape_tex);
				nativeShapeBinding = true;
				changed = current != res->id;
				if (changed)
				{
					QScopedValueRollback<VarType> tempEdit(global::temp_edit, VarType(tmp->id));
					if (slot == "material")
						action_lib_shape_tex_material(ScopeAny(global::_app->id), res->id);
					else if (slot == "normal")
						action_lib_shape_tex_normal(ScopeAny(global::_app->id), res->id);
					else
						action_lib_shape_tex(ScopeAny(global::_app->id), res->id);
					render_world_changed();
				}
			}
			else if (slot == "font")
				tmp->text_font = res->id;
			else
				return MakeTextResult("Unknown slot (use skin, texture, material, normal, font, or sound): " + slot, true);
		}

		if (changed)
		{
			global::_app->project_changed = true;
			if (!nativeShapeBinding)
				project_update_counts();
		}
		QJsonObject out;
		out["ok"] = true;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["resource_save_id"] = res->save_id.ToStr().QStr();
		out["slot"] = slot;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolListResources()
	{
		QJsonArray arr;
		withAll (obj_resource, global::_app->id)
		{
			QJsonObject o;
			o["id"] = qint64(self->id);
			o["save_id"] = self->save_id.ToStr().QStr();
			o["type_id"] = qint64(self->type.ToInt());
			o["filename"] = self->filename.ToStr().QStr();
			o["display_name"] = self->display_name.ToStr().QStr();
			o["ready"] = bool(self->ready);
			arr.append(o);
		}
		QJsonObject out;
		out["count"] = arr.size();
		out["resources"] = arr;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolGetAssetDiagnostics(const QJsonObject& args)
	{
		int offset = 0, limit = 128;
		auto readInt = [&](const char* name, int minimum, int maximum, int& target) {
			if (!args.contains(name))
				return true;
			const QJsonValue raw = args[name];
			const double value = raw.toDouble(-1);
			if (!raw.isDouble() || !std::isfinite(value) || value != std::floor(value) || value < minimum || value > maximum)
				return false;
			target = int(value);
			return true;
		};
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "offset" && it.key() != "limit" && it.key() != "issues_only")
				return MakeTextResult("Unknown asset diagnostic property: " + it.key(), true);
		if (!readInt("offset", 0, std::numeric_limits<int>::max(), offset) ||
			!readInt("limit", 1, 256, limit) || (args.contains("issues_only") && !args["issues_only"].isBool()))
			return MakeTextResult("offset must be nonnegative, limit must be an integer from 1 to 256 and issues_only must be boolean.", true);
		const bool issuesOnly = args["issues_only"].toBool();

		auto* app = global::_app;
		QVector<IntType> ids = project_save_resource_ids(ScopeAny(app->id));
		ids.erase(std::remove_if(ids.begin(), ids.end(), [](IntType id) {
			auto* res = ObjTypeOpt(obj_resource, id);
			return !res || !res->save;
		}), ids.end());
		const qint64 total = ids.size();
		const qint64 end = std::min(total, qint64(offset) + limit);
		const QString folder = app->project_folder.QStr();
		const QDir projectDir(folder);
		const bool checkFolder = !folder.isEmpty() && projectDir.isAbsolute() && projectDir.exists();

		QJsonArray rows;
		int scanned = 0, ready = 0, missing = 0, unchecked = 0, issues = 0;
		for (qint64 i = offset; i < end; ++i)
		{
			auto* res = ObjTypeOpt(obj_resource, ids[int(i)]);
			if (!res)
				continue;
			++scanned;
			const bool nativeReady = bool(res->ready);
			if (nativeReady) ++ready;
			const QString filename = res->filename.ToStr().QStr();
			QString sourceStatus = "not_checked";
			const bool ordinaryFile = res->type == e_res_type_TEXTURE || res->type == e_res_type_SOUND ||
				res->type == e_res_type_FONT || res->type == e_res_type_SKIN || res->type == e_res_type_MODEL;
			if (ordinaryFile && checkFolder && !filename.isEmpty() && filename != "." && filename != ".." &&
				!filename.contains('/') && !filename.contains('\\') && !filename.contains(':') && !QDir::isAbsolutePath(filename))
			{
				const QFileInfo source(projectDir.filePath(filename));
				if (!source.isSymLink())
					sourceStatus = source.isFile() ? "present" : "missing";
			}
			if (sourceStatus == "missing") ++missing;
			if (sourceStatus == "not_checked") ++unchecked;
			const bool hasIssue = !nativeReady || sourceStatus == "missing";
			if (hasIssue) ++issues;
			if (issuesOnly && !hasIssue)
				continue;

			rows.append(QJsonObject{{"save_id", res->save_id.ToStr().QStr()},
				{"type_id", qint64(res->type.ToInt())}, {"display_name", res->display_name.ToStr().QStr()},
				{"filename", filename}, {"native_ready", nativeReady}, {"native_loaded", bool(res->loaded)},
				{"primary_file_status", sourceStatus}, {"has_issue", hasIssue}});
		}
		return MakeJsonResult(QJsonObject{{"assets_ready", IsAssetsReady()}, {"project_loading", bool(load_active())},
			{"count", rows.size()}, {"resources", rows}, {"page", QJsonObject{{"offset", offset}, {"limit", limit},
				{"total", total}, {"scanned", scanned}, {"next_offset", end < total ? QJsonValue(end) : QJsonValue(QJsonValue::Null)}}},
			{"page_counts", QJsonObject{{"ready", ready}, {"not_ready", scanned - ready}, {"missing_primary_file", missing},
				{"primary_file_not_checked", unchecked}, {"issues", issues}}}});
	}

	QJsonObject McpServer::ToolHistoryAction(const QJsonObject& args)
	{
		QString act = args["action"].toString().trimmed().toLower();
		if (act == "undo")
		{
			action_toolbar_undo(ScopeAny(global::_app->id));
			QJsonObject out;
			out["action"] = "undo";
			out["ok"] = true;
			return MakeJsonResult(out);
		}
		if (act == "redo")
		{
			action_toolbar_redo(ScopeAny(global::_app->id));
			QJsonObject out;
			out["action"] = "redo";
			out["ok"] = true;
			return MakeJsonResult(out);
		}
		return MakeTextResult("Unknown history action (use undo or redo): " + act, true);
	}

	QJsonObject McpServer::ToolGetShotContext(const QJsonObject& args)
	{
		const bool explicitCamera = args.contains("camera_save_id");
		if (explicitCamera && (!args["camera_save_id"].isString() || args["camera_save_id"].toString().isEmpty() ||
			args["camera_save_id"].toString().size() > 256))
			return MakeTextResult("camera_save_id must be a nonempty string of at most 256 characters.", true);
		for (auto it = args.constBegin(); it != args.constEnd(); ++it)
			if (it.key() != "camera_save_id" && it.key() != "start_frame" && it.key() != "end_frame" && it.key() != "fps" &&
				it.key() != "start_marker_save_id" && it.key() != "end_marker_save_id" && it.key() != "use_timeline_region")
				return MakeTextResult("Unknown shot context property: " + it.key(), true);

		auto* app = global::_app;
		NativeCueRange range;
		const QString error = ResolveNativeCueRange(args, range);
		if (!error.isEmpty())
			return MakeTextResult(error, true);
		const double start = range.start, end = range.end, fps = args["fps"].toDouble(30);
		const bool frameBounds = range.frameBounds, markerBounds = range.markerBounds, regionBounds = range.regionBounds;
		const auto& region = range.region;
		const auto& markers = range.markers;
		if ((args.contains("start_frame") && (!args["start_frame"].isDouble() || !std::isfinite(start) || start < 0)) ||
			(args.contains("end_frame") && (!args["end_frame"].isDouble() || !std::isfinite(end) || end < 0)) ||
			(args.contains("fps") && (!args["fps"].isDouble() || !std::isfinite(fps) || fps < 1 || fps > RenderMaxFps || fps != std::floor(fps))))
			return MakeTextResult("Frame bounds must be finite nonnegative numbers and fps must be an integer from 1 to 240.", true);
		if ((frameBounds || markerBounds || regionBounds) &&
			(!std::isfinite(start) || !std::isfinite(end) || start < 0 || end <= start))
			return MakeTextResult("Range end must be greater than its nonnegative start.", true);
		const double tempo = app->project_tempo.ToReal();
		const uint64_t frames = start >= 0 && end > start ? ExportJob::FrameCount(start, end, tempo, fps) : 0;

		auto* cam = FindCameraByArg(args);
		if (explicitCamera && !cam)
			return MakeTextResult("Camera timeline not found.", true);
		const char* source = !cam ? "none" : explicitCamera ? "explicit" :
			(app->timeline_camera == cam->id ? "active" : "first_camera");
		QJsonValue camera(QJsonValue::Null);
		if (cam)
		{
			QJsonObject c = SerializeTimelineSummary(cam);
			double first = std::numeric_limits<double>::infinity(), last = -first;
			qint64 count = 0;
			if (List* keys = FindList(cam->keyframe_list))
				for (IntType i = 0; i < keys->vec.size(); ++i)
					if (auto* key = ObjTypeOpt(obj_keyframe, keys->vec[i].value.ToInt()))
					{
						const double frame = key->position.ToReal();
						if (std::isfinite(frame))
						{
							first = std::min(first, frame);
							last = std::max(last, frame);
							++count;
						}
					}
			c["keyframes"] = QJsonObject{{"count", count},
				{"first_frame", count ? QJsonValue(first) : QJsonValue(QJsonValue::Null)},
				{"last_frame", count ? QJsonValue(last) : QJsonValue(QJsonValue::Null)}};
			c["local_lens"] = QJsonObject{{"fov_degrees", cam->value.Value(e_value_CAM_FOV).ToReal()},
				{"use_project_size", bool(cam->value.Value(e_value_CAM_SIZE_USE_PROJECT))},
				{"keep_aspect_ratio", bool(cam->value.Value(e_value_CAM_SIZE_KEEP_ASPECT_RATIO))},
				{"width", cam->value.Value(e_value_CAM_WIDTH).ToReal()}, {"height", cam->value.Value(e_value_CAM_HEIGHT).ToReal()}};
			camera = c;
		}
		qint64 cameras = 0, pointLights = 0, spotLights = 0;
		if (List* tls = FindList(app->project_timeline_list))
			for (IntType i = 0; i < tls->vec.size(); ++i)
				if (auto* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt()))
				{
					if (tl->type == e_tl_type_CAMERA) ++cameras;
					else if (tl->type == e_tl_type_POINT_LIGHT) ++pointLights;
					else if (tl->type == e_tl_type_SPOT_LIGHT) ++spotLights;
				}
		const QString state = app->window_state.QStr();
		const bool exportBlocked = renderQueueRunning || state == "export_movie" || state == "export_image";
		const bool idle = RenderQueueEditorIdle() && !lastExport.Active();
		const QFileInfo project(app->project_file.ToStr().QStr());
		const bool saved = !app->project_changed && project.isFile() &&
			project.suffix().compare("miproject", Qt::CaseInsensitive) == 0;
		QJsonObject out{{"camera", camera}, {"camera_source", source}, {"timeline_marker", app->timeline_marker.ToReal()},
			{"timeline_length", app->timeline_length.ToReal()}, {"project_tempo", tempo},
			{"timeline_playing", bool(app->timeline_playing)}, {"project_width", app->project_video_width.ToReal()},
			{"project_height", app->project_video_height.ToReal()},
			{"scene_counts", QJsonObject{{"cameras", cameras}, {"point_lights", pointLights}, {"spot_lights", spotLights}}},
			{"preview", QJsonObject{{"dispatch_allowed", !exportBlocked && cam != nullptr},
				{"renderers", QJsonArray{"realistic", "standard", "quick"}}, {"window_state", state}}},
			{"video_range", QJsonObject{{"start_frame", start}, {"end_frame", end}, {"fps", fps},
				{"output_frames", frames ? QJsonValue(qint64(frames)) : QJsonValue(QJsonValue::Null)},
				{"seconds", frames ? QJsonValue((end - start) / tempo) : QJsonValue(QJsonValue::Null)},
				{"queue_range_valid", frames > 0 && frames <= RenderMaxFrames}}},
			{"queue_preconditions", QJsonObject{{"editor_idle", idle}, {"saved_project_present", saved},
				{"paused", !renderQueueRunning && renderQueueActive < 0}, {"manifest_not_blocked", !renderQueuePersistenceBlocked},
				{"remaining_slots", qint64(RenderQueueMaxJobs - renderQueue.size())}}}};
		out["timeline_region"] = region;
		out["range_source"] = markerBounds ? "markers" : regionBounds ? "timeline_region" : frameBounds ? "frames" : "full";
		if (markerBounds)
			out["cue_markers"] = markers;
		return MakeJsonResult(out);
	}

	static QJsonObject RenderToneHistogram(const QImage& image)
	{
		std::array<std::array<qint64, 256>, 4> bins{};
		qint64 transparent = 0, partial = 0, opaque = 0, black = 0, white = 0, low = 0, high = 0;
		for (int y = 0; y < image.height(); ++y)
		{
			const uchar* row = image.constScanLine(y);
			for (int x = 0; x < image.width(); ++x, row += 4)
			{
				const int r = row[0], g = row[1], b = row[2], alpha = row[3];
				if (!alpha)
				{
					++transparent;
					continue;
				}
				if (alpha == 255)
					++opaque;
				else
					++partial;
				++bins[0][r];
				++bins[1][g];
				++bins[2][b];
				++bins[3][(2126*r + 7152*g + 722*b + 5000) / 10000];
				const int minimum = std::min({r,g,b}), maximum = std::max({r,g,b});
				black += maximum == 0;
				white += minimum == 255;
				low += minimum == 0;
				high += maximum == 255;
			}
		}
		QJsonObject result{{"transparent_pixels", transparent}, {"partial_alpha_pixels", partial},
			{"opaque_pixels", opaque}, {"visible_pixels", opaque + partial},
			{"rgb_black_pixels", black}, {"rgb_white_pixels", white},
			{"any_channel_zero_pixels", low}, {"any_channel_255_pixels", high}};
		const char* names[]{"red", "green", "blue", "luma_rec709_code"};
		for (int n = 0; n < 4; ++n)
		{
			QJsonArray values;
			for (const auto count : bins[n])
				values.append(count);
			result[names[n]] = values;
		}
		return result;
	}

	QJsonObject McpServer::ToolRenderCameraFrame(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image")
			return MakeTextResult("Cannot render camera frame while an export is in progress.", true);

		obj_timeline* cam = FindCameraByArg(args);
		if (!cam)
			return MakeTextResult("Camera timeline not found.", true);

		const bool cameraScale = args.contains("camera_scale");
		const double scale = args["camera_scale"].toDouble();
		if (cameraScale && (!args["camera_scale"].isDouble() || !std::isfinite(scale) || scale < 0.125 || scale > 1 ||
			args.contains("width") || args.contains("height")))
			return MakeTextResult("camera_scale must be between 0.125 and 1, without explicit width or height.", true);
		double sourceWidth = 0, sourceHeight = 0;
		IntType width = args.contains("width") ? IntType(args["width"].toInt()) : 960;
		IntType height = args.contains("height") ? IntType(args["height"].toInt()) : 540;
		width = std::clamp<IntType>(width, RenderMinSide, RenderMaxWidth);
		height = std::clamp<IntType>(height, RenderMinSide, RenderMaxHeight);

		IntType renderer = e_renderer_REALISTIC;
		if (args.contains("renderer"))
		{
			QString r = args["renderer"].toString().toLower();
			if (r == "standard") renderer = e_renderer_STANDARD;
			else if (r == "quick" || r == "low") renderer = e_renderer_QUICK;
			else if (r != "realistic")
				return MakeTextResult("Unknown renderer: " + r, true);
		}

		auto* app = global::_app;
		double frame = app->timeline_marker.ToReal();
		if (args.contains("frame"))
		{
			if (!args["frame"].isDouble() || !std::isfinite(args["frame"].toDouble()) || args["frame"].toDouble() < 0)
				return MakeTextResult("frame must be a nonnegative number.", true);
			frame = args["frame"].toDouble();
		}
		IntType sampleOverride = 0;
		if (args.contains("samples"))
		{
			double count = args["samples"].toDouble();
			if (count < 1 || count > RenderMaxSamples || count != std::floor(count))
				return MakeTextResult("samples must be an integer from 1 to 256.", true);
			sampleOverride = IntType(count);
		}

		if (args.contains("profile") && !args["profile"].isBool())
			return MakeTextResult("profile must be a boolean.", true);
		if (args.contains("tone_histogram") && !args["tone_histogram"].isBool())
			return MakeTextResult("tone_histogram must be a boolean.", true);
		if (args.contains("scopes") && !args["scopes"].isBool())
			return MakeTextResult("scopes must be a boolean.", true);
		const bool toneHistogram = args["tone_histogram"].toBool();
		const bool wantScopes = args["scopes"].toBool();
		const bool profile = args["profile"].toBool();

		Render::Lut3D lut;
		bool hasLut = false;
		double lutIntensity = 1.0;
		if (args.contains("lut_path") && !args["lut_path"].toString().trimmed().isEmpty())
		{
			const QString lutPath = args["lut_path"].toString().trimmed();
			QFile lutFile(lutPath);
			if (!lutFile.open(QIODevice::ReadOnly))
				return MakeTextResult("Could not open LUT file: " + lutPath, true);
			const QByteArray lutBytes = lutFile.read(16 * 1024 * 1024);
			std::string lutErr;
			if (!Render::Lut3D::ParseCube(std::string(lutBytes.constData(), size_t(lutBytes.size())), lut, lutErr))
				return MakeTextResult("Invalid .cube LUT: " + QString::fromStdString(lutErr), true);
			hasLut = true;
			if (args.contains("lut_intensity"))
			{
				if (!args["lut_intensity"].isDouble())
					return MakeTextResult("lut_intensity must be a number in [0, 1].", true);
				lutIntensity = args["lut_intensity"].toDouble();
				if (!std::isfinite(lutIntensity) || lutIntensity < 0.0 || lutIntensity > 1.0)
					return MakeTextResult("lut_intensity must be a number in [0, 1].", true);
			}
		}

		bool hasRegion = false;
		std::array<double, 4> regionNorm{0, 0, 1, 1};
		if (args.contains("region"))
		{
			const QJsonArray rArr = args["region"].toArray();
			if (!args["region"].isArray() || rArr.size() != 4)
				return MakeTextResult("region must be [x, y, w, h] normalized in [0, 1].", true);
			for (int i = 0; i < 4; ++i)
			{
				if (!rArr[i].isDouble() || !std::isfinite(rArr[i].toDouble()))
					return MakeTextResult("region elements must be finite numbers.", true);
				regionNorm[i] = rArr[i].toDouble();
			}
			if (regionNorm[0] < 0.0 || regionNorm[1] < 0.0 || regionNorm[2] <= 0.0 || regionNorm[3] <= 0.0 ||
				regionNorm[0] + regionNorm[2] > 1.0 + 1e-9 || regionNorm[1] + regionNorm[3] > 1.0 + 1e-9)
				return MakeTextResult("region [x, y, w, h] must lie within [0, 1] with positive w and h.", true);
			hasRegion = true;
		}
		QElapsedTimer timer;
		QJsonObject timings;
		qint64 lastTime = 0;
		if (profile)
			timer.start();
		auto mark = [&](const char* stage) {
			if (profile)
			{
				qint64 now = timer.nsecsElapsed();
				timings[stage] = (now - lastTime) / 1000000.0;
				lastTime = now;
			}
		};

		PreviewGlScope graphics;
		if (!graphics.Start())
			return MakeTextResult("Could not acquire preview OpenGL rendering state.", true);

		QString savePath = args["save_path"].toString().trimmed();

		IntType renderPass = e_render_pass_COMBINED;
		QString renderPassName = "combined";
		if (args.contains("render_pass") && !args["render_pass"].toString().trimmed().isEmpty())
		{
			renderPassName = args["render_pass"].toString().trimmed().toLower();
			static const QMap<QString, IntType> passMap{
				{"combined", e_render_pass_COMBINED}, {"beauty", e_render_pass_COMBINED},
				{"depth", e_render_pass_DEPTH}, {"normal", e_render_pass_NORMAL},
				{"material", e_render_pass_MATERIAL}, {"diffuse", e_render_pass_DIFFUSE},
				{"specular", e_render_pass_SPECULAR}, {"ao", e_render_pass_AO},
				{"shadows", e_render_pass_SHADOWS}, {"indirect", e_render_pass_INDIRECT},
				{"reflections", e_render_pass_REFLECTIONS}, {"fog", e_render_pass_FOG},
				{"mask", e_render_pass_MASK}, {"glow", e_render_pass_GLOW},
				{"subsurface", e_render_pass_SUBSURFACE}, {"emissive", e_render_pass_EMISSIVE},
				{"roughness", e_render_pass_ROUGHNESS}, {"metallic", e_render_pass_METALLIC},
				{"fresnel", e_render_pass_FRESNEL}, {"ssao_mask", e_render_pass_SSAO_MASK},
				{"bloom_threshold", e_render_pass_BLOOM_THRESHOLD}, {"bloom_blur", e_render_pass_BLOOM_BLUR}
			};
			if (!passMap.contains(renderPassName))
				return MakeTextResult("Unknown render_pass: " + renderPassName, true);
			renderPass = passMap[renderPassName];
		}

		auto settings = std::tie(
			app->project_render_pass,
			app->project_render_ssao,
			app->project_render_ssao_blur_passes,
			app->project_render_shadows,
			app->project_render_shadows_blur_quality,
			app->project_render_shadows_jittered,
			app->project_render_shadows_sun_cascades,
			app->project_render_shadows_sun_buffer_size,
			app->project_render_shadows_spot_buffer_size,
			app->project_render_shadows_point_buffer_size,
			app->project_render_glow,
			app->project_render_aa,
			app->project_render_aa_mode,
			app->project_render_aa_power,
			app->project_render_dof_quality,
			app->project_render_dof_realistic_blur,
			app->project_render_motion_blur_quality,
			app->project_render_samples,
			app->project_render_shadows_transparent,
			app->project_render_subsurface_samples,
			app->project_render_indirect,
			app->project_render_indirect_precision,
			app->project_render_indirect_resolution,
			app->project_render_indirect_bounces,
			app->project_render_reflections,
			app->project_render_reflections_precision,
			app->project_render_reflections_resolution,
			app->project_render_reflections_bounces,
			global::renderer_current, global::render_lights, global::render_effects,
			global::render_background, global::render_hidden, global::render_watermark,
			global::render_active, global::render_use_samples);
		auto previous = std::apply([](const auto&... value) { return std::make_tuple(value...); }, settings);
		VarType prevMarker = app->timeline_marker;
		VarType prevMarkerPrevious = app->timeline_marker_previous;
		VarType prevCam = app->timeline_camera;
		VarType savedEnv = null_;
		VarType surf = null_;
		bool renderStarted = false;
		bool renderSucceeded = false;
		const bool retainNativeAtlas = IS_OPENGL && qgetenv("MINEIMATOR_RETAIN_NATIVE_POINT_ATLAS") == "1";
		const IntType nativePointSide = app->project_render_shadows_point_buffer_size.ToInt();
		obj_render_preset_renderer* renderPreset = nullptr;
		VarType prevPresetSamples;
		if (renderer == e_renderer_REALISTIC)
		{
			obj_render_preset* preset = ObjTypeOpt(obj_render_preset,
				DsMap(global::render_preset_map).Value(app->project_render_preset.Value(renderer)).ToInt());
			if (preset && preset->has_realistic)
				renderPreset = ObjTypeOpt(obj_render_preset_renderer, preset->renderer.Value(renderer).ToInt());
		}

		auto restoreState = [&]() {
			if (renderStarted)
			{
				graphics.RestoreRenderTarget();
				if (retainNativeAtlas && renderSucceeded)
					FreePreviewRenderPoolsRetainingNativeAtlas(ScopeAny(app->id), nativePointSide);
				else
					render_free(ScopeAny(app->id));
				if (surf != null_ && surface_exists(surf.ToInt()))
					surface_free(surf.ToInt());
				global::render_target = null_;
			}
			if (renderPreset && sampleOverride)
				renderPreset->samples = prevPresetSamples;
			settings = previous;
			app->timeline_marker = prevMarker;
			app_update_animate(ScopeAny(app->id), true, savedEnv, true);
			app->timeline_marker_previous = prevMarkerPrevious;
			app->timeline_camera = prevCam;
			global::render_samples = -IntType(1);
			global::render_samples_done = false;
			render_world_changed();
			view_changed();
			graphics.Stop();
		};
		auto restore = qScopeGuard([&]() { restoreState(); });

		if (renderPreset && sampleOverride)
		{
			prevPresetSamples = renderPreset->samples;
			renderPreset->samples = sampleOverride;
		}
		if (sampleOverride)
			app->project_render_samples = sampleOverride;

		mark("setup");
		app->project_render_pass = renderPass;
		global::render_pass = renderPass;
		global::renderer_current = renderer;
		global::render_hidden = false;
		app->timeline_marker = frame;
		savedEnv = app_update_animate(ScopeAny(app->id), true, null_, true);
		app->timeline_camera = cam->id;
		if (cameraScale)
		{
			const bool projectSize = cam->value.Value(e_value_CAM_SIZE_USE_PROJECT) > 0;
			sourceWidth = projectSize ? app->project_video_width.ToReal() : cam->value.Value(e_value_CAM_WIDTH).ToReal();
			sourceHeight = projectSize ? app->project_video_height.ToReal() : cam->value.Value(e_value_CAM_HEIGHT).ToReal();
			const double w = std::round(sourceWidth * scale), h = std::round(sourceHeight * scale);
			if (!std::isfinite(w) || !std::isfinite(h) || w < RenderMinSide || w > RenderMaxWidth ||
				h < RenderMinSide || h > RenderMaxHeight)
				return MakeTextResult("Scaled camera resolution is outside preview limits. Choose another camera_scale.", true);
			width = IntType(w);
			height = IntType(h);
		}

		bool removeBg = args.contains("remove_background") && args["remove_background"].toBool();
		global::render_lights = (renderer != e_renderer_QUICK || app->setting_quick_mode_shading > 0);
		global::render_effects = true;
		global::render_background = !removeBg;
		global::render_watermark = false;
		global::render_active = StringType("image");
		global::render_samples = -IntType(1);
		global::render_samples_done = false;

		mark("animate");
		IntType maxSteps = 1;
		RenderPassProfile passProfile(profile);
		renderStarted = true;
		for (IntType s = 0; s < maxSteps; s++)
		{
			render_start(ScopeAny(app->id), surf, cam->id, global::render_active, RealType(width), RealType(height));
			if (renderer == e_renderer_REALISTIC)
				maxSteps = std::clamp<IntType>(app->project_render_samples.ToInt(), 1, RenderMaxSamples);
			if (renderer == e_renderer_REALISTIC || renderer == e_renderer_STANDARD)
				render_high(ScopeAny(app->id));
			else
				render_low(ScopeAny(app->id));
			surf = render_done();
			if (renderer != e_renderer_REALISTIC || global::render_samples_done)
				break;
		}
		passProfile.Stop();
		if (surf == null_ || !surface_exists(surf.ToInt()))
			return MakeTextResult("Failed to render camera frame.", true);
		mark("render");
		Surface* imageSurface = FindSurface(surface_prepare_save_lib(surf, removeBg));
		if (!imageSurface)
			return MakeTextResult("Failed to prepare rendered frame PNG.", true);
		GFX->SubmitBatch();
		QByteArray pngBytes;
		QBuffer buffer(&pngBytes);
		QJsonObject histogram;
		QJsonObject scopesObj;
		QString savedExrPath;
		QString exrSource;
		double exrMaxVal = 0.0;
		{
			QImage image = imageSurface->ToImage();
			if (hasRegion)
			{
				const int rx = std::clamp(int(std::floor(regionNorm[0] * image.width())), 0, image.width() - 1);
				const int ry = std::clamp(int(std::floor(regionNorm[1] * image.height())), 0, image.height() - 1);
				const int rw = std::clamp(int(std::round(regionNorm[2] * image.width())), 1, image.width() - rx);
				const int rh = std::clamp(int(std::round(regionNorm[3] * image.height())), 1, image.height() - ry);
				image = image.copy(rx, ry, rw, rh);
			}
			if (hasLut && lutIntensity > 0.0)
			{
				image = image.convertToFormat(QImage::Format_RGBA8888);
				for (int y = 0; y < image.height(); ++y)
				{
					uchar* row = image.scanLine(y);
					for (int x = 0; x < image.width(); ++x, row += 4)
					{
						if (!row[3]) continue;
						const double r = row[0] / 255.0, g = row[1] / 255.0, b = row[2] / 255.0;
						const auto mapped = lut.Sample(r, g, b);
						row[0] = uchar(std::clamp(std::lround((r * (1.0 - lutIntensity) + mapped[0] * lutIntensity) * 255.0), 0L, 255L));
						row[1] = uchar(std::clamp(std::lround((g * (1.0 - lutIntensity) + mapped[1] * lutIntensity) * 255.0), 0L, 255L));
						row[2] = uchar(std::clamp(std::lround((b * (1.0 - lutIntensity) + mapped[2] * lutIntensity) * 255.0), 0L, 255L));
					}
				}
			}
			if (args.contains("selective_hsl") && args["selective_hsl"].isObject())
			{
				const QJsonObject ho = args["selective_hsl"].toObject();
				Render::SelectiveHslParams hp;
				hp.targetHueDeg = ho["target_hue_deg"].toDouble(0.0);
				hp.hueWidthDeg = std::clamp(ho["hue_width_deg"].toDouble(30.0), 1.0, 180.0);
				hp.featherDeg = std::clamp(ho["feather_deg"].toDouble(15.0), 0.0, 90.0);
				hp.hueShiftDeg = std::clamp(ho["hue_shift_deg"].toDouble(0.0), -180.0, 180.0);
				hp.saturationMul = std::clamp(ho["saturation_mul"].toDouble(1.0), 0.0, 3.0);
				hp.lightnessAdd = std::clamp(ho["lightness_add"].toDouble(0.0), -1.0, 1.0);
				image = image.convertToFormat(QImage::Format_RGBA8888);
				for (int y = 0; y < image.height(); ++y)
				{
					uchar* row = image.scanLine(y);
					for (int x = 0; x < image.width(); ++x, row += 4)
					{
						if (!row[3]) continue;
						const auto outRgb = Render::ApplySelectiveHsl(row[0] / 255.0, row[1] / 255.0, row[2] / 255.0, hp);
						row[0] = uchar(std::clamp(std::lround(outRgb[0] * 255.0), 0L, 255L));
						row[1] = uchar(std::clamp(std::lround(outRgb[1] * 255.0), 0L, 255L));
						row[2] = uchar(std::clamp(std::lround(outRgb[2] * 255.0), 0L, 255L));
					}
				}
			}
			if (args.contains("denoise") && args["denoise"].isObject())
			{
				const QJsonObject dn = args["denoise"].toObject();
				const double strength = std::clamp(dn["strength"].toDouble(0.5), 0.0, 1.0);
				const int radius = std::clamp(dn["radius"].toInt(2), 1, 4);
				const double colorSigma = std::clamp(dn["color_sigma"].toDouble(0.12), 0.01, 1.0);
				image = image.convertToFormat(QImage::Format_RGBA8888);
				Render::DenoiseRgbaBilateral(image.bits(), image.width(), image.height(), strength, radius, colorSigma);
			}
			const int pngQuality = args["fast_png"].toBool(false) ? 95 : -1;
			if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "png", pngQuality))
				return MakeTextResult("Failed to encode rendered frame PNG.", true);
			mark("readback_encode");
			const QString exrPath = args["exr_path"].toString().trimmed();
			if (!exrPath.isEmpty())
			{
				std::vector<std::uint8_t> exrBytes;
				const bool canReadNativeHdr = !hasRegion && !args.contains("lut_path") &&
					!args.contains("selective_hsl") && !args.contains("denoise") &&
					renderPass == e_render_pass_COMBINED && renderer == e_renderer_REALISTIC;
				if (canReadNativeHdr && global::render_surface_hdr.Size() > 0)
				{
					Surface* hdrSurf = FindSurface(global::render_surface_hdr.Value(IntType(0)).ToInt());
					if (hdrSurf && hdrSurf->frameBuffer &&
						hdrSurf->size.width() == width && hdrSurf->size.height() == height &&
						(hdrSurf->frameBuffer->format == surface_rgba32float || hdrSurf->frameBuffer->format == surface_rgba16float))
					{
						const int nPx = width * height;
						if (hdrSurf->frameBuffer->format == surface_rgba32float)
						{
							std::vector<float> fbuf(std::size_t(nPx) * 4u, 0.0f);
							hdrSurf->frameBuffer->CopyData(true, reinterpret_cast<uchar*>(fbuf.data()));
							for (float v : fbuf)
								if (std::isfinite(v) && v > exrMaxVal) exrMaxVal = v;
							exrBytes = Render::EncodeLinearFloatRgbaExr(fbuf.data(), width, height);
							exrSource = "hdr_float32";
						}
						else
						{
							std::vector<std::uint16_t> hbuf(std::size_t(nPx) * 4u, 0u);
							hdrSurf->frameBuffer->CopyData(true, reinterpret_cast<uchar*>(hbuf.data()));
							for (std::uint16_t h : hbuf)
							{
								const float v = Render::DecodeHalfToFloat(h);
								if (std::isfinite(v) && v > exrMaxVal) exrMaxVal = v;
							}
							exrBytes = Render::EncodeLinearHalfRgbaExr(hbuf.data(), width, height);
							exrSource = "hdr_float16";
						}
					}
				}
				if (exrBytes.empty())
				{
					const QImage rgba = image.format() == QImage::Format_RGBA8888 ? image : image.convertToFormat(QImage::Format_RGBA8888);
					exrBytes = Render::EncodeLinearRgbaExr(rgba.constBits(), rgba.width(), rgba.height());
					exrSource = "srgb_linearized";
					exrMaxVal = 1.0;
				}
				if (exrBytes.empty() || !QDir().mkpath(QFileInfo(exrPath).absolutePath()))
					return MakeTextResult("Failed to encode linear OpenEXR file.", true);
				QSaveFile exrFile(exrPath);
				if (!exrFile.open(QIODevice::WriteOnly) ||
					exrFile.write(reinterpret_cast<const char*>(exrBytes.data()), qint64(exrBytes.size())) != qint64(exrBytes.size()) ||
					!exrFile.commit())
					return MakeTextResult("Failed to write OpenEXR file: " + exrPath, true);
				savedExrPath = exrPath;
			}
			if (toneHistogram)
			{
				histogram = RenderToneHistogram(image);
				mark("tone_histogram");
			}
			if (wantScopes)
			{
				const QImage rgba = image.format() == QImage::Format_RGBA8888 ? image : image.convertToFormat(QImage::Format_RGBA8888);
				const auto sc = Render::AnalyzeRgbaScopes(rgba.constBits(), rgba.width(), rgba.height(), 32);
				QJsonArray wf;
				for (const auto& col : sc.waveform)
					wf.append(QJsonObject{{"min_luma", col.minLuma}, {"mean_luma", col.meanLuma}, {"max_luma", col.maxLuma},
						{"mean_r", col.meanR}, {"mean_g", col.meanG}, {"mean_b", col.meanB}, {"visible_pixels", qint64(col.visiblePixels)}});
				QJsonArray sectors;
				for (const auto v : sc.vectorscope.hueSectors)
					sectors.append(qint64(v));
				scopesObj = QJsonObject{
					{"waveform", wf},
					{"vectorscope", QJsonObject{
						{"visible_pixels", qint64(sc.vectorscope.visiblePixels)},
						{"mean_cb", sc.vectorscope.meanCb},
						{"mean_cr", sc.vectorscope.meanCr},
						{"mean_chroma", sc.vectorscope.meanChroma},
						{"max_chroma", sc.vectorscope.maxChroma},
						{"skin_tone_aligned_ratio", sc.vectorscope.skinToneAlignedRatio},
						{"hue_sectors", sectors}
					}}
				};
				mark("scopes");
			}
		}
		if (!pngBytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a")) ||
			!pngBytes.endsWith(QByteArray::fromHex("0000000049454e44ae426082")))
			return MakeTextResult("Failed to encode rendered frame PNG.", true);
		mark("read_png");
		if (!savePath.isEmpty())
		{
			if (!QDir().mkpath(QFileInfo(savePath).absolutePath()))
				return MakeTextResult("Failed to create render output directory.", true);
			QSaveFile output(savePath);
			if (!output.open(QIODevice::WriteOnly) || output.write(pngBytes) != pngBytes.size() || !output.commit())
				return MakeTextResult("Failed to save rendered frame: " + savePath, true);
		}

		mark("save");
		QJsonObject imgItem;
		imgItem["type"] = "image";
		imgItem["mimeType"] = "image/png";
		imgItem["data"] = QString::fromLatin1(pngBytes.toBase64());

		QJsonObject meta;
		meta["camera_save_id"] = cam->save_id.ToStr().QStr();
		meta["frame"] = frame;
		meta["width"] = qint64(width);
		meta["height"] = qint64(height);
		if (cameraScale)
		{
			meta["camera_scale"] = scale;
			meta["source_width"] = sourceWidth;
			meta["source_height"] = sourceHeight;
		}
		if (toneHistogram)
			meta["tone_histogram"] = histogram;
		if (wantScopes)
			meta["scopes"] = scopesObj;
		if (hasLut)
		{
			meta["lut_applied"] = true;
			meta["lut_size"] = lut.size;
			meta["lut_type"] = lut.type == Render::Lut3D::Type::Lut1D ? "1d" : "3d";
			meta["lut_intensity"] = lutIntensity;
		}
		if (hasRegion)
			meta["region"] = QJsonArray{regionNorm[0], regionNorm[1], regionNorm[2], regionNorm[3]};
		if (renderPass != e_render_pass_COMBINED)
			meta["render_pass"] = renderPassName;
		meta["bytes"] = pngBytes.size();
		meta["samples"] = qint64(renderer == e_renderer_REALISTIC ? global::render_samples : IntType(1));
		if (!savePath.isEmpty())
			meta["saved_path"] = savePath;
		if (!savedExrPath.isEmpty())
		{
			meta["exr_path"] = savedExrPath;
			meta["exr_source"] = exrSource;
			meta["exr_max_value"] = exrMaxVal;
		}

		mark("response");
		renderSucceeded = true;
		if (profile)
		{
			restore.dismiss();
			restoreState();
			mark("restore");
			timings["total"] = lastTime / 1000000.0;
			meta["timing_ms"] = timings;
			auto storageJson = [](const RenderPassProfile::StorageStats& stats) {
				QJsonObject data;
				data["updates"] = qint64(stats.updates);
				data["requested_bytes"] = qint64(stats.requestedBytes);
				data["cpu_ms"] = stats.nanoseconds / 1000000.0;
				return data;
			};
			QJsonObject storage;
			RenderPassProfile::StorageStats totalStorage;
			for (std::size_t i = 0; i <= RenderPassProfile::Count; i++)
			{
				const auto& stats = passProfile.Storage(i);
				storage[i == RenderPassProfile::Count ? "outside_render_high" : RenderPassProfile::names[i]] = storageJson(stats);
				totalStorage.Add(stats);
			}
			storage["total"] = storageJson(totalStorage);
			meta["framebuffer_storage"] = storage;
			meta["point_shadow_passes"] = qint64(passProfile.pointShadowPasses);
			meta["point_multiview_passes"] = qint64(passProfile.pointMultiviewPasses);
			if (renderer != e_renderer_QUICK)
			{
				QJsonObject passes;
				for (std::size_t i = 0; i < RenderPassProfile::Count; i++)
					passes[RenderPassProfile::names[i]] = passProfile.Milliseconds(RenderPassProfile::Stage(i));
				meta["render_pass_ms"] = passes;
			}
		}

		QJsonObject txtItem;
		txtItem["type"] = "text";
		txtItem["text"] = QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact));

		QJsonArray content;
		content.append(txtItem);
		content.append(imgItem);
		QJsonObject res;
		res["content"] = content;
		res["isError"] = false;
		return res;
	}

	QJsonObject McpServer::ToolListMaterialPresets()
	{
		QJsonArray items;
		for (const auto& preset : MaterialGraph::BuiltinMaterialPresets())
		{
			QJsonObject entry{
				{"id", QString::fromLatin1(preset.id)},
				{"name", QString::fromLatin1(preset.name)},
				{"category", QString::fromLatin1(preset.category)},
				{"description", QString::fromLatin1(preset.description)}
			};
			if (auto doc = MaterialGraph::LoadDocument(QString::fromLatin1(preset.graphJson)); doc && doc->compiled)
			{
				entry["version"] = MaterialGraph::GraphJson(*doc->compiled)["version"];
				entry["outputs"] = MaterialGraph::OutputJson(*doc->compiled);
			}
			items.append(entry);
		}
		const auto stats = MaterialGraph::CacheStats();
		return MakeJsonResult(QJsonObject{
			{"presets", items},
			{"compile_cache", QJsonObject{{"hits", stats.hits}, {"misses", stats.misses}, {"entries", stats.entries}}}
		});
	}

	QJsonObject McpServer::ToolApplyMaterialPreset(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image" ||
			global::_app->window_busy != "" || global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish the active editor operation first.", true);
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl || !MaterialGraph::Supports(tl))
			return MakeTextResult("Target shape timeline not found.", true);
		const QString presetId = args["preset_id"].toString().trimmed();
		const auto* preset = MaterialGraph::FindMaterialPreset(presetId);
		if (!preset)
			return MakeTextResult("Unknown material preset: " + presetId, true);
		auto doc = MaterialGraph::LoadDocument(QString::fromLatin1(preset->graphJson));
		if (!doc || !doc->compiled)
			return MakeTextResult("Failed to compile material preset.", true);
		const QString before = tl->materialGraph ? tl->materialGraph->serialized : QString();
		if (!MaterialGraph::SetDocument(tl, doc))
			return MakeTextResult("Failed to apply material preset.", true);
		QJsonObject out = MaterialGraph::Describe(tl);
		out["preset_id"] = QString::fromLatin1(preset->id);
		out["changed"] = before != doc->serialized;
		return MakeJsonResult(out);
	}

	struct NamedGradePreset
	{
		const char* id;
		const char* name;
		const char* description;
		double warmth, lift, gradeGamma, gain, contrast, contrastPivot;
		const char* liftColor;
		const char* gammaColor;
		const char* gainColor;
	};

	static const std::vector<NamedGradePreset>& BuiltinGradePresets()
	{
		static const std::vector<NamedGradePreset> presets{
			{"cinematic_teal_orange", "Cinematic Teal & Orange", "Cool shadows with warm golden highlights and gentle contrast.", 0.12, -0.04, 1.02, 1.08, 1.15, 0.48, "#DDEEFF", "#FFFFFF", "#FFF0DC"},
			{"noir_monochrome", "High Contrast Noir", "Deep crushed shadows and crisp highlight contrast for dramatic noir.", -0.18, -0.12, 0.92, 1.18, 1.45, 0.5, "#E0E6EE", "#FFFFFF", "#FFFFFF"},
			{"warm_golden_hour", "Golden Hour", "Warm sunset lift and golden midtone glow.", 0.35, 0.03, 1.06, 1.1, 1.08, 0.5, "#FFE8D6", "#FFF4E6", "#FFE5C4"},
			{"cool_moonlight", "Cool Moonlight", "Deep nocturnal blue shadows and crisp silvery highlights.", -0.35, -0.08, 0.94, 0.95, 1.18, 0.45, "#C8DCFF", "#E6F0FF", "#F0F6FF"},
			{"vintage_film", "Vintage Film Stock", "Lifted milky blacks, warm highlights, and soft contrast.", 0.18, 0.08, 1.08, 0.96, 0.92, 0.52, "#EBE4DC", "#FFF8EE", "#FFEDD8"},
			{"high_contrast_drama", "High Contrast Drama", "Punchy contrast around mid-gray with deep shadows.", 0.0, -0.06, 0.98, 1.12, 1.32, 0.5, "#FFFFFF", "#FFFFFF", "#FFFFFF"},
			{"neutral_reset", "Neutral Reset", "Reset creative grade to neutral defaults.", 0.0, 0.0, 1.0, 1.0, 1.0, 0.5, "#FFFFFF", "#FFFFFF", "#FFFFFF"}
		};
		return presets;
	}

	QJsonObject McpServer::ToolListGradePresets()
	{
		QJsonArray items;
		for (const auto& p : BuiltinGradePresets())
		{
			items.append(QJsonObject{
				{"id", QString::fromLatin1(p.id)},
				{"name", QString::fromLatin1(p.name)},
				{"description", QString::fromLatin1(p.description)},
				{"preset", QJsonObject{
					{"format", "mineimator-grade"}, {"version", 1},
					{"warmth", p.warmth}, {"lift", p.lift}, {"grade_gamma", p.gradeGamma},
					{"gain", p.gain}, {"contrast", p.contrast}, {"contrast_pivot", p.contrastPivot},
					{"lift_color", QString::fromLatin1(p.liftColor)},
					{"grade_gamma_color", QString::fromLatin1(p.gammaColor)},
					{"gain_color", QString::fromLatin1(p.gainColor)}
				}}
			});
		}
		return MakeJsonResult(QJsonObject{{"presets", items}});
	}

	QJsonObject McpServer::ToolApplyNamedGradePreset(const QJsonObject& args)
	{
		const QString id = args["preset_id"].toString().trimmed();
		for (const auto& p : BuiltinGradePresets())
		{
			if (id.compare(QString::fromLatin1(p.id), Qt::CaseInsensitive) == 0)
			{
				QJsonObject preset{
					{"format", "mineimator-grade"}, {"version", 1},
					{"warmth", p.warmth}, {"lift", p.lift}, {"grade_gamma", p.gradeGamma},
					{"gain", p.gain}, {"contrast", p.contrast}, {"contrast_pivot", p.contrastPivot},
					{"lift_color", QString::fromLatin1(p.liftColor)},
					{"grade_gamma_color", QString::fromLatin1(p.gammaColor)},
					{"gain_color", QString::fromLatin1(p.gainColor)}
				};
				return ToolApplyGradePreset(QJsonObject{{"preset", preset}});
			}
		}
		return MakeTextResult("Unknown grade preset: " + id, true);
	}

	static obj_timeline* FindTimelineBySaveId(const QString& sid)
	{
		return FindTimelineByArg(QJsonObject{{"save_id", sid}});
	}

	QJsonObject McpServer::ToolCreateLightingRig(const QJsonObject& args)
	{
		const QString preset = args["preset"].toString().trimmed().toLower();
		struct LightSpec { const char* name; const char* type; double azDeg; double elDeg; double distMul; double kelvin; double strength; };
		QVector<LightSpec> specs;
		if (preset == "three_point")
			specs = {{"Key Light", "spot_light", 35, 35, 1.0, 5600, 1.6}, {"Fill Light", "area_light", -45, 18, 1.15, 6500, 0.7}, {"Rim Light", "spot_light", 155, 40, 1.05, 4500, 1.3}};
		else if (preset == "rembrandt")
			specs = {{"Rembrandt Key", "spot_light", 45, 42, 1.0, 4800, 1.9}, {"Soft Fill", "area_light", -60, 15, 1.4, 7200, 0.35}, {"Hair Rim", "spot_light", 165, 48, 1.1, 5600, 0.9}};
		else if (preset == "high_key")
			specs = {{"Main Soft Key", "area_light", 25, 30, 1.0, 6200, 1.5}, {"Broad Fill", "area_light", -35, 25, 1.05, 6500, 1.25}, {"Back Wash", "area_light", 180, 35, 1.2, 6500, 1.1}};
		else if (preset == "low_key_noir")
			specs = {{"Hard Noir Key", "spot_light", 65, 38, 0.95, 5200, 2.2}, {"Edge Rim", "spot_light", -145, 30, 1.0, 7800, 1.4}};
		else if (preset == "golden_hour_rim")
			specs = {{"Sun Rim", "spot_light", 140, 16, 1.2, 2800, 2.4}, {"Sky Fill", "area_light", -40, 45, 1.3, 8500, 0.65}, {"Warm Bounce", "point_light", 20, 8, 0.9, 3400, 0.5}};
		else if (preset == "neon_cyberpunk")
			specs = {{"Cyan Key", "spot_light", 50, 25, 1.0, 12000, 1.8}, {"Warm Accent", "spot_light", -55, 22, 1.0, 2200, 1.7}, {"Top Rim", "area_light", 180, 55, 1.1, 9000, 1.0}};
		else
			return MakeTextResult("Unknown lighting rig preset: " + preset, true);

		std::array<double, 3> target{0, 0, 12};
		if (args.contains("target_save_id") && !args["target_save_id"].toString().isEmpty())
		{
			obj_timeline* t = FindTimelineBySaveId(args["target_save_id"].toString());
			if (!t)
				return MakeTextResult("target_save_id not found.", true);
			target = {t->value.Value(e_value_POS_X).ToReal(), t->value.Value(e_value_POS_Y).ToReal(), t->value.Value(e_value_POS_Z).ToReal()};
		}
		else if (args["target_pos"].isArray() && args["target_pos"].toArray().size() == 3)
		{
			const auto arr = args["target_pos"].toArray();
			target = {arr[0].toDouble(), arr[1].toDouble(), arr[2].toDouble()};
		}
		const double dist = std::clamp(args["distance"].toDouble(120.0), 10.0, 2000.0);
		const double scale = std::clamp(args["intensity_scale"].toDouble(1.0), 0.05, 10.0);
		const QString rigName = args["name"].toString().trimmed().isEmpty() ? ("Lighting Rig (" + preset + ")") : args["name"].toString().trimmed();

		QJsonObject folderRes = ToolCreateObject(QJsonObject{{"type", "folder"}, {"name", rigName}});
		if (folderRes["isError"].toBool())
			return folderRes;
		const QString folderId = QJsonDocument::fromJson(folderRes["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object()["save_id"].toString();

		constexpr double DegToRad = 3.14159265358979323846 / 180.0;
		QJsonArray createdLights;
		for (const auto& spec : specs)
		{
			const double az = spec.azDeg * DegToRad, el = spec.elDeg * DegToRad;
			const double d = dist * spec.distMul;
			const double lx = target[0] + std::sin(az) * std::cos(el) * d;
			const double ly = target[1] - std::cos(az) * std::cos(el) * d;
			const double lz = target[2] + std::sin(el) * d;
			const double dx = target[0] - lx, dy = target[1] - ly, dz = target[2] - lz;
			const double horiz = std::hypot(dx, dy);
			const double rotZ = std::atan2(-dx, dy) / DegToRad;
			const double rotX = -std::atan2(dz, std::max(1e-6, horiz)) / DegToRad;
			QJsonObject vals{
				{"POS_X", lx}, {"POS_Y", ly}, {"POS_Z", lz},
				{"ROT_X", rotX}, {"ROT_Z", rotZ},
				{"LIGHT_STRENGTH", spec.strength * scale},
				{"LIGHT_RANGE", d * 3.0}
			};
			QJsonObject lRes = ToolCreateObject(QJsonObject{{"type", QString::fromLatin1(spec.type)}, {"name", QString::fromLatin1(spec.name)}, {"parent_save_id", folderId}, {"values", vals}});
			if (lRes["isError"].toBool())
				return lRes;
			const QString lightId = QJsonDocument::fromJson(lRes["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object()["save_id"].toString();
			ToolSetLightTemperature(QJsonObject{{"save_id", lightId}, {"kelvin", spec.kelvin}});
			createdLights.append(QJsonObject{{"save_id", lightId}, {"name", QString::fromLatin1(spec.name)}, {"type", QString::fromLatin1(spec.type)}, {"kelvin", spec.kelvin}, {"strength", spec.strength * scale}});
		}
		return MakeJsonResult(QJsonObject{{"preset", preset}, {"folder_save_id", folderId}, {"target", QJsonArray{target[0], target[1], target[2]}}, {"lights", createdLights}});
	}

	QJsonObject McpServer::ToolCreateCameraRig(const QJsonObject& args)
	{
		const QString mode = args["mode"].toString().trimmed().toLower();
		if (mode != "dolly" && mode != "orbit" && mode != "crane" && mode != "dolly_zoom")
			return MakeTextResult("mode must be dolly, orbit, crane, or dolly_zoom.", true);
		const int startFrame = std::max(0, args["start_frame"].toInt(0));
		const int endFrame = std::max(startFrame + 1, args["end_frame"].toInt(60));
		const int steps = std::clamp(args["steps"].toInt(9), 2, 64);
		const double radius = std::clamp(args["radius"].toDouble(140.0), 10.0, 2000.0);
		const double height = args["height"].toDouble(35.0);
		const double focalMm = std::clamp(args["focal_mm"].toDouble(50.0), 8.0, 400.0);

		std::array<double, 3> target{0, 0, 12};
		if (args.contains("target_save_id") && !args["target_save_id"].toString().isEmpty())
		{
			obj_timeline* t = FindTimelineBySaveId(args["target_save_id"].toString());
			if (!t)
				return MakeTextResult("target_save_id not found.", true);
			target = {t->value.Value(e_value_POS_X).ToReal(), t->value.Value(e_value_POS_Y).ToReal(), t->value.Value(e_value_POS_Z).ToReal()};
		}
		else if (args["target_pos"].isArray() && args["target_pos"].toArray().size() == 3)
		{
			const auto arr = args["target_pos"].toArray();
			target = {arr[0].toDouble(), arr[1].toDouble(), arr[2].toDouble()};
		}

		QString camId = args["camera_save_id"].toString().trimmed();
		if (camId.isEmpty())
		{
			QJsonObject cRes = ToolCreateObject(QJsonObject{{"type", "camera"}, {"name", "Camera Rig (" + mode + ")"}});
			if (cRes["isError"].toBool())
				return cRes;
			camId = QJsonDocument::fromJson(cRes["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object()["save_id"].toString();
		}
		else if (!FindTimelineBySaveId(camId))
			return MakeTextResult("camera_save_id not found.", true);

		auto readVec = [](const QJsonValue& v, std::array<double, 3> fallback) {
			if (v.isArray() && v.toArray().size() == 3)
			{
				const auto a = v.toArray();
				return std::array<double, 3>{a[0].toDouble(), a[1].toDouble(), a[2].toDouble()};
			}
			return fallback;
		};
		const auto startPos = readVec(args["start_pos"], {target[0] - radius * 0.6, target[1] - radius, target[2] + height});
		const auto endPos = readVec(args["end_pos"], mode == "crane"
			? std::array<double, 3>{target[0], target[1] - radius * 0.6, target[2] + height + radius * 0.6}
			: mode == "dolly_zoom"
				? std::array<double, 3>{target[0], target[1] - radius * 0.45, target[2] + height}
				: std::array<double, 3>{target[0] + radius * 0.6, target[1] - radius, target[2] + height});
		const double startAng = args["start_angle"].toDouble(0.0);
		const double endAng = args["end_angle"].toDouble(180.0);
		constexpr double DegToRad = 3.14159265358979323846 / 180.0;
		const double d0 = std::max(1.0, std::hypot(std::hypot(startPos[0] - target[0], startPos[1] - target[1]), startPos[2] - target[2]));

		QJsonArray authoredFrames;
		int prevFrame = -1;
		for (int i = 0; i < steps; ++i)
		{
			const double t = double(i) / double(steps - 1);
			const int frame = int(std::lround(startFrame + (endFrame - startFrame) * t));
			if (frame == prevFrame) continue;
			prevFrame = frame;
			std::array<double, 3> pos{};
			if (mode == "orbit")
			{
				const double ang = (startAng + (endAng - startAng) * t) * DegToRad;
				pos = {target[0] + std::sin(ang) * radius, target[1] - std::cos(ang) * radius, target[2] + height};
			}
			else
			{
				const double s = t * t * (3.0 - 2.0 * t);
				for (int k = 0; k < 3; ++k)
					pos[k] = startPos[k] + (endPos[k] - startPos[k]) * s;
			}
			const double dx = target[0] - pos[0], dy = target[1] - pos[1], dz = target[2] - pos[2];
			const double horiz = std::hypot(dx, dy);
			const double rotZ = std::atan2(-dx, dy) / DegToRad;
			const double rotX = -std::atan2(dz, std::max(1e-6, horiz)) / DegToRad;
			QJsonObject vals{
				{"POS_X", pos[0]}, {"POS_Y", pos[1]}, {"POS_Z", pos[2]},
				{"ROT_X", rotX}, {"ROT_Z", rotZ},
				{"TRANSITION", "easeinoutquad"}
			};
			if (mode == "dolly_zoom")
			{
				const double di = std::max(1.0, std::hypot(horiz, dz));
				const double fMm = std::clamp(focalMm * (di / d0), 8.0, 400.0);
				// 36mm full-frame horizontal sensor -> vertical FOV (24mm height)
				const double fovDeg = 2.0 * std::atan(24.0 / (2.0 * fMm)) / DegToRad;
				vals["CAM_FOV"] = std::clamp(fovDeg, 5.0, 140.0);
			}
			ToolAddKeyframe(QJsonObject{{"save_id", camId}, {"frame", frame}, {"values", vals}});
			authoredFrames.append(frame);
		}
		return MakeJsonResult(QJsonObject{
			{"camera_save_id", camId}, {"mode", mode},
			{"frames", authoredFrames}, {"target", QJsonArray{target[0], target[1], target[2]}}
		});
	}

	QJsonObject McpServer::ToolGetLensPresets()
	{
		QJsonArray lenses{
			QJsonObject{{"id", "prime_18mm"}, {"name", "18mm Ultra-Wide"}, {"focal_mm", 18.0}, {"use", "Establishing landscapes and architecture"}},
			QJsonObject{{"id", "prime_24mm"}, {"name", "24mm Wide"}, {"focal_mm", 24.0}, {"use", "Dynamic environmental storytelling"}},
			QJsonObject{{"id", "prime_35mm"}, {"name", "35mm Cinema Standard"}, {"focal_mm", 35.0}, {"use", "Natural narrative wide-medium shots"}},
			QJsonObject{{"id", "prime_50mm"}, {"name", "50mm Normal"}, {"focal_mm", 50.0}, {"use", "Human-eye perspective, classic dialogue"}},
			QJsonObject{{"id", "prime_85mm"}, {"name", "85mm Portrait"}, {"focal_mm", 85.0}, {"use", "Flattering close-ups with shallow DOF"}},
			QJsonObject{{"id", "prime_135mm"}, {"name", "135mm Telephoto"}, {"focal_mm", 135.0}, {"use", "Strong background compression"}},
			QJsonObject{{"id", "prime_200mm"}, {"name", "200mm Long Telephoto"}, {"focal_mm", 200.0}, {"use", "Extreme compression and distant subjects"}}
		};
		QJsonArray aspects{
			QJsonObject{{"id", "full_frame_16_9"}, {"name", "16:9 UHD"}, {"width", 1920}, {"height", 1080}},
			QJsonObject{{"id", "scope_239"}, {"name", "2.39:1 Anamorphic Scope"}, {"width", 2048}, {"height", 858}},
			QJsonObject{{"id", "flat_185"}, {"name", "1.85:1 Cinema Flat"}, {"width", 1998}, {"height", 1080}},
			QJsonObject{{"id", "vertical_9_16"}, {"name", "9:16 Vertical Social"}, {"width", 1080}, {"height", 1920}},
			QJsonObject{{"id", "imax_143"}, {"name", "1.43:1 IMAX"}, {"width", 1544}, {"height", 1080}}
		};
		return MakeJsonResult(QJsonObject{{"lenses", lenses}, {"aspects", aspects}});
	}

	QJsonObject McpServer::ToolApplyLensPreset(const QJsonObject& args)
	{
		const QString camId = args["camera_save_id"].toString().trimmed();
		obj_timeline* cam = FindTimelineBySaveId(camId);
		if (!cam || cam->type != e_tl_type_CAMERA)
			return MakeTextResult("Camera timeline not found.", true);
		QJsonObject result{{"camera_save_id", camId}};
		if (args.contains("lens_preset") && !args["lens_preset"].toString().isEmpty())
		{
			const QString id = args["lens_preset"].toString().trimmed().toLower();
			static const QMap<QString, double> lensMap{
				{"prime_18mm", 18.0}, {"prime_24mm", 24.0}, {"prime_35mm", 35.0},
				{"prime_50mm", 50.0}, {"prime_85mm", 85.0}, {"prime_135mm", 135.0}, {"prime_200mm", 200.0}
			};
			if (!lensMap.contains(id))
				return MakeTextResult("Unknown lens_preset: " + id, true);
			const double frame = args.contains("frame") ? args["frame"].toDouble() : 0.0;
			QJsonObject r = ToolSetCameraLens(QJsonObject{{"camera_save_id", camId}, {"frame", frame}, {"focal_length_mm", lensMap[id]}});
			if (r["isError"].toBool()) return r;
			result["focal_mm"] = lensMap[id];
		}
		if (args.contains("aspect_preset") && !args["aspect_preset"].toString().isEmpty())
		{
			const QString id = args["aspect_preset"].toString().trimmed().toLower();
			static const QMap<QString, QPair<int, int>> aspectMap{
				{"full_frame_16_9", {1920, 1080}}, {"scope_239", {2048, 858}},
				{"flat_185", {1998, 1080}}, {"vertical_9_16", {1080, 1920}}, {"imax_143", {1544, 1080}}
			};
			if (!aspectMap.contains(id))
				return MakeTextResult("Unknown aspect_preset: " + id, true);
			const auto dim = aspectMap[id];
			QJsonObject r = ToolSetTimelineValues(QJsonObject{{"save_id", camId}, {"values", QJsonObject{
				{"CAM_SIZE_USE_PROJECT", false}, {"CAM_WIDTH", dim.first}, {"CAM_HEIGHT", dim.second}
			}}});
			if (r["isError"].toBool()) return r;
			result["width"] = dim.first;
			result["height"] = dim.second;
		}
		return MakeJsonResult(result);
	}

	QJsonObject McpServer::ToolShiftKeyframes(const QJsonObject& args)
	{
		const QJsonArray ids = args["save_ids"].toArray();
		if (ids.isEmpty())
			return MakeTextResult("save_ids must be a non-empty array.", true);
		const double startF = args["start_frame"].toDouble(-1), endF = args["end_frame"].toDouble(-1);
		const double delta = args["delta_frames"].toDouble(0);
		if (!ValidKeyframeFrame(startF) || !ValidKeyframeFrame(endF) || startF > endF ||
			!std::isfinite(delta) || delta != std::floor(delta))
			return MakeTextResult("Invalid start_frame, end_frame, or integer delta_frames.", true);
		QJsonArray targets;
		for (const auto& v : ids)
		{
			obj_timeline* tl = FindTimelineBySaveId(v.toString());
			if (!tl || tl->type == e_tl_type_AUDIO_TRACK || !tl->animated || tl->lock)
				return MakeTextResult("Each save_id must be an unlocked animated non-audio timeline.", true);
			List* keys = FindList(tl->keyframe_list);
			if (!keys) continue;
			for (IntType n = 0; n < keys->vec.size(); ++n)
			{
				auto* key = ObjTypeOpt(obj_keyframe, keys->vec[n].value.ToInt());
				if (!key) continue;
				const double pos = key->position.ToReal();
				if (pos >= startF && pos <= endF)
				{
					const double dst = pos + delta;
					if (!ValidKeyframeFrame(dst))
						return MakeTextResult("Shifted keyframe destination is out of range.", true);
					targets.append(QJsonObject{{"save_id", v.toString()}, {"frame", pos}, {"new_frame", dst}});
				}
			}
		}
		if (targets.isEmpty())
			return MakeJsonResult(QJsonObject{{"changed", 0}, {"matched", 0}});
		return ToolMoveExistingKeys(QJsonObject{{"targets", targets}}, false);
	}

	QJsonObject McpServer::ToolAlignTimelines(const QJsonObject& args)
	{
		const QJsonArray ids = args["save_ids"].toArray();
		const QString axis = args["axis"].toString().trimmed().toLower();
		const QString mode = args["mode"].toString().trimmed().toLower();
		if (ids.isEmpty() || (axis != "x" && axis != "y" && axis != "z") ||
			(mode != "min" && mode != "center" && mode != "max" && mode != "distribute" && mode != "ground"))
			return MakeTextResult("Provide non-empty save_ids, axis (x/y/z), and mode (min/center/max/distribute/ground).", true);
		const QString valueKey = axis == "x" ? "POS_X" : axis == "y" ? "POS_Y" : "POS_Z";
		const IntType valEnum = axis == "x" ? e_value_POS_X : axis == "y" ? e_value_POS_Y : e_value_POS_Z;
		QVector<QPair<QString, double>> items;
		for (const auto& v : ids)
		{
			obj_timeline* tl = FindTimelineBySaveId(v.toString());
			if (!tl) return MakeTextResult("Timeline not found: " + v.toString(), true);
			items.push_back({v.toString(), tl->value.Value(valEnum).ToReal()});
		}
		if (mode == "distribute" && items.size() < 2)
			return MakeTextResult("distribute mode requires at least 2 timelines.", true);
		double minV = items[0].second, maxV = items[0].second;
		for (const auto& it : items) { minV = std::min(minV, it.second); maxV = std::max(maxV, it.second); }
		QJsonArray updated;
		for (int i = 0; i < items.size(); ++i)
		{
			double targetVal = items[i].second;
			if (mode == "ground") targetVal = 0.0;
			else if (mode == "min") targetVal = minV;
			else if (mode == "max") targetVal = maxV;
			else if (mode == "center") targetVal = 0.5 * (minV + maxV);
			else if (mode == "distribute") targetVal = minV + (maxV - minV) * (double(i) / double(items.size() - 1));
			QJsonObject r = ToolSetTimelineValues(QJsonObject{{"save_id", items[i].first}, {"values", QJsonObject{{valueKey, targetVal}}}});
			if (r["isError"].toBool()) return r;
			updated.append(QJsonObject{{"save_id", items[i].first}, {valueKey, targetVal}});
		}
		return MakeJsonResult(QJsonObject{{"axis", axis}, {"mode", mode}, {"updated", updated}});
	}

	QJsonObject McpServer::ToolSyncMarkersToAudioPeaks(const QJsonObject& args)
	{
		const QString resId = args["resource_save_id"].toString().trimmed();
		const double threshold = std::clamp(args["threshold"].toDouble(0.55), 0.05, 0.99);
		const int minGap = std::clamp(args["min_gap_frames"].toInt(12), 1, 600);
		const int offsetFrame = std::max(0, args["offset_frame"].toInt(0));
		const QString prefix = args["prefix"].toString("Beat").trimmed();
		const int maxMarkers = std::clamp(args["max_markers"].toInt(32), 1, 128);

		QJsonObject wfRes = ToolGetAudioWaveform(QJsonObject{{"resource_save_id", resId}, {"buckets", 256}});
		if (wfRes["isError"].toBool())
			return wfRes;
		const QJsonObject wfObj = QJsonDocument::fromJson(wfRes["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object();
		const double duration = wfObj["duration_seconds"].toDouble(0.0);
		const double tempo = std::max(1.0, global::_app->project_tempo.ToReal());
		const QJsonArray buckets = wfObj["buckets"].toArray();
		if (buckets.isEmpty() || !(duration > 0.0))
			return MakeJsonResult(QJsonObject{{"created", QJsonArray{}}, {"peaks_found", 0}});

		QVector<double> amps;
		amps.reserve(buckets.size());
		for (const auto& b : buckets)
		{
			const auto o = b.toObject();
			const double peak = std::max({std::abs(o["left_min"].toDouble()), std::abs(o["left_max"].toDouble()),
				std::abs(o["right_min"].toDouble()), std::abs(o["right_max"].toDouble())});
			amps.push_back(peak);
		}
		QJsonArray created;
		int lastFrame = -minGap - 1;
		for (int i = 0; i < amps.size() && created.size() < maxMarkers; ++i)
		{
			if (amps[i] < threshold) continue;
			if (i > 0 && amps[i] < amps[i - 1]) continue;
			if (i + 1 < amps.size() && amps[i] < amps[i + 1]) continue;
			const double sec = (double(i) / double(amps.size())) * duration;
			const int frame = offsetFrame + int(std::lround(sec * tempo));
			if (frame - lastFrame < minGap) continue;
			lastFrame = frame;
			const QString name = QString("%1 %2").arg(prefix.isEmpty() ? "Beat" : prefix).arg(created.size() + 1);
			QJsonObject mRes = ToolTimelineMarkers(QJsonObject{{"action", "add"}, {"frame", frame}, {"name", name}});
			if (!mRes["isError"].toBool())
				created.append(QJsonObject{{"frame", frame}, {"name", name}, {"amplitude", amps[i]}});
		}
		return MakeJsonResult(QJsonObject{{"resource_save_id", resId}, {"peaks_found", created.size()}, {"created", created}});
	}

	QJsonObject McpServer::ToolRenderPreflight(const QJsonObject& args)
	{
		QJsonArray blockers, warnings;
		obj_timeline* cam = FindCameraByArg(args);
		if (!cam)
			blockers.append("No active or matching camera timeline in scene.");
		const int w = global::_app->project_video_width.ToInt();
		const int h = global::_app->project_video_height.ToInt();
		const int samples = global::_app->project_render_samples.ToInt();
		if (w < RenderMinSide || h < RenderMinSide)
			blockers.append("Project video resolution is below minimum dimensions.");
		if (samples > 64)
			warnings.append(QString("High sample count (%1) may significantly increase render time.").arg(samples));
		const double startF = args.contains("start_frame") ? args["start_frame"].toDouble() : 0.0;
		const double endF = args.contains("end_frame") ? args["end_frame"].toDouble() : global::_app->timeline_length.ToReal();
		if (endF < startF)
			blockers.append("end_frame is less than start_frame.");
		int missingResources = 0;
		withAll (obj_resource, noone)
		{
			if (!self->ready && self->filename != STR(0))
				++missingResources;
		}
		if (missingResources > 0)
			warnings.append(QString("%1 resource(s) are not ready or missing.").arg(missingResources));
		if (args.contains("output_path") && !args["output_path"].toString().trimmed().isEmpty())
		{
			const QFileInfo fi(args["output_path"].toString().trimmed());
			if (!fi.isAbsolute())
				blockers.append("output_path must be an absolute path.");
			else if (!fi.absoluteDir().exists())
				warnings.append("Output parent directory does not yet exist: " + fi.absolutePath());
		}
		return MakeJsonResult(QJsonObject{
			{"ready", blockers.isEmpty()},
			{"camera_save_id", cam ? cam->save_id.ToStr().QStr() : QString()},
			{"width", w}, {"height", h}, {"samples", samples},
			{"start_frame", startF}, {"end_frame", endF},
			{"missing_resources", missingResources},
			{"blockers", blockers}, {"warnings", warnings}
		});
	}

	QJsonObject McpServer::ToolIntrospectCapabilities()
	{
		QJsonArray graphOps;
		for (const char* op : MaterialGraph::OpNames)
			graphOps.append(QString::fromLatin1(op));
		graphOps.append("uv_checker");
		graphOps.append("uv_stripes");
		const auto cacheStats = MaterialGraph::CacheStats();
		return MakeJsonResult(QJsonObject{
			{"material_graph", QJsonObject{
				{"max_version", 10}, {"max_nodes", int(MaterialGraph::MaxNodes)},
				{"ops", graphOps},
				{"compile_cache", QJsonObject{{"hits", cacheStats.hits}, {"misses", cacheStats.misses}, {"entries", cacheStats.entries}}}
			}},
			{"renderers", QJsonArray{"quick", "standard", "realistic"}},
			{"limits", QJsonObject{{"min_side", int(RenderMinSide)}, {"max_width", int(RenderMaxWidth)}, {"max_height", int(RenderMaxHeight)}, {"max_samples", int(RenderMaxSamples)}, {"max_keyframe_batch", int(MaxKeyframeBatch)}}},
			{"lighting_rig_presets", QJsonArray{"three_point", "rembrandt", "high_key", "low_key_noir", "golden_hour_rim", "neon_cyberpunk"}},
			{"camera_rig_modes", QJsonArray{"dolly", "orbit", "crane", "dolly_zoom"}},
			{"lut_formats", QJsonArray{"cube_1d", "cube_3d"}},
			{"scopes", QJsonArray{"tone_histogram", "waveform", "vectorscope"}}
		});
	}

	QJsonObject McpServer::ToolGetSceneSnapshot(const QJsonObject& args)
	{
		const int maxObjects = std::clamp(args["max_objects"].toInt(100), 1, 500);
		QJsonArray cameras, lights, objects;
		int totalTimelines = 0, audioTracks = 0, missingResources = 0;
		withAll (obj_timeline, noone)
		{
			++totalTimelines;
			const QString sid = self->save_id.ToStr().QStr();
			const QString name = self->display_name.ToStr().QStr();
			if (self->type == e_tl_type_CAMERA)
				cameras.append(QJsonObject{{"save_id", sid}, {"name", name}, {"pos", QJsonArray{self->value.Value(e_value_POS_X).ToReal(), self->value.Value(e_value_POS_Y).ToReal(), self->value.Value(e_value_POS_Z).ToReal()}}});
			else if (self->type == e_tl_type_POINT_LIGHT || self->type == e_tl_type_SPOT_LIGHT || self->type == e_tl_type_AREA_LIGHT)
				lights.append(QJsonObject{{"save_id", sid}, {"name", name}, {"type", self->type == e_tl_type_POINT_LIGHT ? "point" : self->type == e_tl_type_SPOT_LIGHT ? "spot" : "area"}});
			else if (self->type == e_tl_type_AUDIO_TRACK)
				++audioTracks;
			else if (objects.size() < maxObjects && self->part_of == null_)
				objects.append(QJsonObject{{"save_id", sid}, {"name", name}, {"hidden", self->hide > 0}});
		}
		withAll (obj_resource, noone)
		{
			if (!self->ready && self->filename != STR(0))
				++missingResources;
		}
		return MakeJsonResult(QJsonObject{
			{"project_name", global::_app->project_name.ToStr().QStr()},
			{"project_changed", bool(global::_app->project_changed > 0)},
			{"timeline_marker", global::_app->timeline_marker.ToReal()},
			{"timeline_length", global::_app->timeline_length.ToReal()},
			{"tempo", global::_app->project_tempo.ToReal()},
			{"total_timelines", totalTimelines},
			{"audio_tracks", audioTracks},
			{"missing_resources", missingResources},
			{"cameras", cameras}, {"lights", lights}, {"objects", objects}
		});
	}

	QJsonObject McpServer::ToolBatchExecute(const QJsonObject& args)
	{
		const QJsonArray steps = args["steps"].toArray();
		if (steps.isEmpty() || steps.size() > 64)
			return MakeTextResult("steps must contain 1 to 64 tool calls.", true);
		const bool rollback = args.contains("rollback_on_error") ? args["rollback_on_error"].toBool(true) : true;
		const IntType initialCommitted = IntType(global::_app->history_amount) - IntType(global::_app->history_pos);
		QJsonArray results;
		for (int i = 0; i < steps.size(); ++i)
		{
			const QJsonObject step = steps[i].toObject();
			const QString tool = step["tool"].toString().trimmed();
			if (tool.isEmpty() || tool == "batch_execute")
				return MakeTextResult("Invalid or recursive tool in batch_execute at step " + QString::number(i), true);
			const QJsonObject toolArgs = step["arguments"].toObject();
			QJsonObject res = HandleToolsCall(QJsonObject{{"name", tool}, {"arguments", toolArgs}});
			results.append(QJsonObject{{"step", i}, {"tool", tool}, {"isError", res["isError"].toBool()}, {"result", res}});
			if (res["isError"].toBool())
			{
				int undone = 0;
				if (rollback)
				{
					ScopeAny appScope(global::_app->id);
					const IntType currentCommitted = IntType(global::_app->history_amount) - IntType(global::_app->history_pos);
					const IntType toUndo = std::max<IntType>(0, currentCommitted - initialCommitted);
					for (IntType u = 0; u < toUndo && undone < 256; ++u)
					{
						action_toolbar_undo(appScope);
						++undone;
					}
				}
				return MakeJsonResult(QJsonObject{
					{"ok", false}, {"failed_step", i}, {"rolled_back", rollback}, {"undone_actions", undone}, {"results", results}
				}, true);
			}
		}
		return MakeJsonResult(QJsonObject{{"ok", true}, {"completed_steps", steps.size()}, {"results", results}});
	}

	QJsonObject McpServer::ToolExportRenderPasses(const QJsonObject& args)
	{
		const QString outDir = args["output_directory"].toString().trimmed();
		const QJsonArray passes = args["passes"].toArray();
		if (outDir.isEmpty() || !QFileInfo(outDir).isAbsolute() || passes.isEmpty() || passes.size() > 16)
			return MakeTextResult("Provide an absolute output_directory and 1 to 16 render pass names.", true);
		if (!QDir().mkpath(outDir))
			return MakeTextResult("Could not create output_directory: " + outDir, true);
		const QString prefix = args["prefix"].toString("pass").trimmed();
		QJsonArray exported;
		for (const auto& pVal : passes)
		{
			const QString passName = pVal.toString().trimmed().toLower();
			if (passName.isEmpty())
				return MakeTextResult("Pass names must be non-empty strings.", true);
			QJsonObject callArgs;
			for (const char* k : {"camera_save_id", "frame", "width", "height", "renderer", "samples"})
				if (args.contains(k))
					callArgs[k] = args[k];
			if (!callArgs.contains("renderer"))
				callArgs["renderer"] = "realistic";
			callArgs["render_pass"] = passName;
			const QString filePath = QDir(outDir).filePath((prefix.isEmpty() ? "pass" : prefix) + "_" + passName + ".png");
			callArgs["save_path"] = filePath;
			QJsonObject res = ToolRenderCameraFrame(callArgs);
			if (res["isError"].toBool())
				return res;
			exported.append(QJsonObject{{"pass", passName}, {"path", filePath}});
		}
		return MakeJsonResult(QJsonObject{{"output_directory", outDir}, {"exported", exported}});
	}

	QJsonObject McpServer::ToolConfigureHdriEnvironment(const QJsonObject& args)
	{
		QJsonObject envArgs;
		if (args.contains("ambient_color")) envArgs["ambient_color"] = args["ambient_color"];
		if (args.contains("fog_show")) envArgs["fog_show"] = args["fog_show"];
		if (args.contains("fog_color")) envArgs["fog_color"] = args["fog_color"];
		if (args.contains("fog_distance")) envArgs["fog_distance"] = args["fog_distance"];
		if (args.contains("fog_size")) envArgs["fog_size"] = args["fog_size"];
		if (!envArgs.isEmpty())
		{
			QJsonObject r = ToolSetEnvironment(envArgs);
			if (r["isError"].toBool()) return r;
		}
		if (args.contains("rotation") && args["rotation"].isDouble())
		{
			global::_app->env_background_image_rotation = args["rotation"].toDouble();
			global::_app->project_changed = true;
		}
		if (args.contains("indirect_lighting") && args["indirect_lighting"].isBool())
		{
			global::_app->project_render_indirect = args["indirect_lighting"].toBool();
			global::_app->project_changed = true;
		}
		if (args.contains("indirect_bounces") && args["indirect_bounces"].isDouble())
		{
			global::_app->project_render_indirect_bounces = std::clamp(args["indirect_bounces"].toInt(), 1, 8);
			global::_app->project_changed = true;
		}
		if (args.contains("image_path") && !args["image_path"].toString().trimmed().isEmpty())
		{
			QJsonObject imp = ToolImportAsset(QJsonObject{{"path", args["image_path"].toString().trimmed()}});
			if (imp["isError"].toBool()) return imp;
			const QString resId = QJsonDocument::fromJson(imp["content"].toArray()[0].toObject()["text"].toString().toUtf8()).object()["save_id"].toString();
			withAll (obj_resource, noone)
			{
				if (self->save_id.ToStr().QStr() == resId)
				{
					global::_app->env_background_image = self->id;
					global::_app->env_background_image_show = true;
					global::_app->env_background_image_type = StringType("sphere");
					global::_app->project_changed = true;
					break;
				}
			}
		}
		render_world_changed();
		return MakeJsonResult(QJsonObject{
			{"background_image_show", bool(global::_app->env_background_image_show > 0)},
			{"background_image_rotation", global::_app->env_background_image_rotation.ToReal()},
			{"indirect_lighting", bool(global::_app->project_render_indirect > 0)},
			{"indirect_bounces", qint64(global::_app->project_render_indirect_bounces)}
		});
	}

	QJsonObject McpServer::ToolRetargetPose(const QJsonObject& args)
	{
		obj_timeline* srcRoot = FindTimelineBySaveId(args["source_save_id"].toString());
		obj_timeline* dstRoot = FindTimelineBySaveId(args["target_save_id"].toString());
		if (!srcRoot || !dstRoot)
			return MakeTextResult("source_save_id and target_save_id must exist.", true);
		QMap<QString, obj_timeline*> srcBones, dstBones;
		std::vector<std::string> srcNames, dstNames;
		withAll (obj_timeline, noone)
		{
			if (self->part_of == srcRoot->id)
			{
				const QString n = self->model_part_name.ToStr().QStr().isEmpty() ? self->display_name.ToStr().QStr() : self->model_part_name.ToStr().QStr();
				srcBones[n] = ObjTypeOpt(obj_timeline, self->id);
				srcNames.push_back(n.toStdString());
			}
			else if (self->part_of == dstRoot->id)
			{
				const QString n = self->model_part_name.ToStr().QStr().isEmpty() ? self->display_name.ToStr().QStr() : self->model_part_name.ToStr().QStr();
				dstBones[n] = ObjTypeOpt(obj_timeline, self->id);
				dstNames.push_back(n.toStdString());
			}
		}
		const auto mapping = Animation::MatchRigBones(srcNames, dstNames);
		QJsonArray matchedArr, unmatchedArr;
		for (const auto& [dstKey, srcKey] : mapping.matched)
		{
			obj_timeline* s = srcBones.value(QString::fromStdString(srcKey), nullptr);
			obj_timeline* d = dstBones.value(QString::fromStdString(dstKey), nullptr);
			if (!s || !d) continue;
			QJsonObject vals{
				{"ROT_X", s->value.Value(e_value_ROT_X).ToReal()},
				{"ROT_Y", s->value.Value(e_value_ROT_Y).ToReal()},
				{"ROT_Z", s->value.Value(e_value_ROT_Z).ToReal()},
				{"BEND_ANGLE_X", s->value.Value(e_value_BEND_ANGLE_X).ToReal()},
				{"BEND_ANGLE_Y", s->value.Value(e_value_BEND_ANGLE_Y).ToReal()},
				{"BEND_ANGLE_Z", s->value.Value(e_value_BEND_ANGLE_Z).ToReal()}
			};
			ToolSetTimelineValues(QJsonObject{{"save_id", d->save_id.ToStr().QStr()}, {"values", vals}});
			matchedArr.append(QJsonObject{{"target", QString::fromStdString(dstKey)}, {"source", QString::fromStdString(srcKey)}});
		}
		for (const auto& u : mapping.unmatchedTargets)
			unmatchedArr.append(QString::fromStdString(u));
		return MakeJsonResult(QJsonObject{
			{"matched_count", matchedArr.size()},
			{"unmatched_count", unmatchedArr.size()},
			{"matched", matchedArr},
			{"unmatched", unmatchedArr}
		});
	}

	QJsonObject McpServer::ToolSmoothKeyframes(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineBySaveId(args["save_id"].toString());
		if (!tl || !tl->animated || tl->lock)
			return MakeTextResult("An unlocked animated timeline is required.", true);
		const double startF = args["start_frame"].toDouble(-1), endF = args["end_frame"].toDouble(-1);
		if (!ValidKeyframeFrame(startF) || !ValidKeyframeFrame(endF) || startF > endF)
			return MakeTextResult("Invalid start_frame / end_frame.", true);
		const QString transition = args["transition"].toString("easeinoutquad").trimmed().toLower();
		List* keys = FindList(tl->keyframe_list);
		if (!keys)
			return MakeJsonResult(QJsonObject{{"updated", 0}});
		QJsonArray frames;
		for (IntType n = 0; n < keys->vec.size(); ++n)
		{
			auto* key = ObjTypeOpt(obj_keyframe, keys->vec[n].value.ToInt());
			if (!key) continue;
			const double pos = key->position.ToReal();
			if (pos >= startF && pos <= endF)
			{
				QJsonObject r = ToolAddKeyframe(QJsonObject{{"save_id", args["save_id"].toString()}, {"frame", pos}, {"values", QJsonObject{{"TRANSITION", transition}}}});
				if (r["isError"].toBool()) return r;
				frames.append(pos);
			}
		}
		return MakeJsonResult(QJsonObject{{"save_id", args["save_id"].toString()}, {"transition", transition}, {"updated", frames.size()}, {"frames", frames}});
	}

	QJsonObject McpServer::ToolSampleTimelineMotion(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image" ||
			global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish active exports before sampling motion.", true);
		const QJsonArray idArr = args["save_ids"].toArray();
		if (idArr.isEmpty() || idArr.size() > 32)
			return MakeTextResult("save_ids must contain 1 to 32 timeline IDs.", true);
		QVector<obj_timeline*> timelines;
		QVector<QString> saveIds;
		for (const auto& v : idArr)
		{
			const QString sid = v.toString().trimmed();
			obj_timeline* tl = FindTimelineBySaveId(sid);
			if (!tl) return MakeTextResult("Timeline not found: " + sid, true);
			timelines.push_back(tl);
			saveIds.push_back(sid);
		}
		QVector<double> frames;
		if (args.contains("frames") && args["frames"].isArray())
		{
			for (const auto& fv : args["frames"].toArray())
			{
				const double f = fv.toDouble(-1.0);
				if (!fv.isDouble() || !std::isfinite(f) || f < 0.0)
					return MakeTextResult("All frames must be nonnegative numbers.", true);
				frames.push_back(f);
			}
		}
		else if (args.contains("start_frame") && args.contains("end_frame"))
		{
			const double sf = args["start_frame"].toDouble(-1.0);
			const double ef = args["end_frame"].toDouble(-1.0);
			const double step = std::max(0.25, args["step"].toDouble(1.0));
			if (!std::isfinite(sf) || !std::isfinite(ef) || sf < 0.0 || ef <= sf)
				return MakeTextResult("Provide valid start_frame < end_frame.", true);
			for (double f = sf; f <= ef + 1e-6 && frames.size() < 128; f += step)
				frames.push_back(f);
		}
		if (frames.size() < 2 || frames.size() > 128)
			return MakeTextResult("Provide 2 to 128 frames to sample.", true);
		for (int i = 1; i < frames.size(); ++i)
			if (frames[i] <= frames[i - 1])
				return MakeTextResult("Frames must be strictly increasing.", true);

		auto* app = global::_app;
		const VarType prevMarker = app->timeline_marker;
		const VarType prevMarkerPrev = app->timeline_marker_previous;
		const VarType prevChanged = app->project_changed;
		VarType savedEnv = null_;
		auto restore = qScopeGuard([&]() {
			app->timeline_marker = prevMarker;
			app_update_animate(ScopeAny(app->id), true, savedEnv, true);
			app->timeline_marker_previous = prevMarkerPrev;
			app->project_changed = prevChanged;
		});

		QVector<std::vector<Animation::MotionSample>> allSamples(timelines.size());
		for (int fi = 0; fi < frames.size(); ++fi)
		{
			app->timeline_marker = frames[fi];
			VarType env = app_update_animate(ScopeAny(app->id), true, savedEnv, true);
			if (fi == 0) savedEnv = env;
			for (int ti = 0; ti < timelines.size(); ++ti)
			{
				obj_timeline* tl = timelines[ti];
				Animation::MotionSample s;
				s.frame = frames[fi];
				s.worldPos = { tl->world_pos.Value(X_).ToReal(), tl->world_pos.Value(Y_).ToReal(), tl->world_pos.Value(Z_).ToReal() };
				s.rot = { tl->value.Value(e_value_ROT_X).ToReal(), tl->value.Value(e_value_ROT_Y).ToReal(), tl->value.Value(e_value_ROT_Z).ToReal() };
				allSamples[ti].push_back(s);
			}
		}

		Animation::MotionQualityConfig cfg;
		cfg.fps = std::max(1.0, app->project_tempo.ToReal());
		cfg.speedSpikeThreshold = std::max(0.0, args["speed_spike_threshold"].toDouble(200.0));
		cfg.jerkSpikeThreshold = std::max(0.0, args["jerk_spike_threshold"].toDouble(5000.0));
		cfg.checkFootSlide = args["check_foot_slide"].toBool(false);
		cfg.groundZ = args["ground_z"].toDouble(0.0);
		cfg.contactTolerance = std::max(0.0, args["contact_tolerance"].toDouble(0.5));
		cfg.footSlideThreshold = std::max(0.0, args["foot_slide_threshold"].toDouble(0.25));

		auto anomalyArr = [](const std::vector<Animation::MotionAnomaly>& list) {
			QJsonArray arr;
			for (const auto& a : list)
				arr.append(QJsonObject{{"frame", a.frame}, {"value", a.value}, {"threshold", a.threshold}});
			return arr;
		};

		QJsonArray timelineReports;
		for (int ti = 0; ti < timelines.size(); ++ti)
		{
			const auto rep = Animation::AnalyzeMotion(allSamples[ti], cfg);
			QJsonArray sampleArr;
			for (const auto& s : allSamples[ti])
				sampleArr.append(QJsonObject{
					{"frame", s.frame},
					{"world_pos", QJsonArray{s.worldPos[0], s.worldPos[1], s.worldPos[2]}},
					{"rot", QJsonArray{s.rot[0], s.rot[1], s.rot[2]}}
				});
			timelineReports.append(QJsonObject{
				{"save_id", saveIds[ti]},
				{"arc_length", rep.arcLength},
				{"max_speed", rep.maxSpeed},
				{"max_acceleration", rep.maxAcceleration},
				{"max_jerk", rep.maxJerk},
				{"speed_spikes", anomalyArr(rep.speedSpikes)},
				{"jerk_spikes", anomalyArr(rep.jerkSpikes)},
				{"foot_slides", anomalyArr(rep.footSlides)},
				{"samples", sampleArr}
			});
		}
		return MakeJsonResult(QJsonObject{
			{"fps", cfg.fps},
			{"frame_count", frames.size()},
			{"timelines", timelineReports}
		});
	}

	QJsonObject McpServer::ToolRenderContactSheet(const QJsonObject& args)
	{
		const QJsonArray frameArr = args["frames"].toArray();
		if (frameArr.size() < 2 || frameArr.size() > 16)
			return MakeTextResult("frames must contain 2 to 16 frame numbers.", true);
		const int cols = std::clamp(args["columns"].toInt(4), 1, 8);
		const int tileW = std::clamp(args["tile_width"].toInt(240), 64, 640);
		const int tileH = std::clamp(args["tile_height"].toInt(135), 64, 360);
		const QString renderer = args["renderer"].toString("standard").toLower();
		const int samples = std::clamp(args["samples"].toInt(2), 1, 64);
		const int rows = (frameArr.size() + cols - 1) / cols;

		QImage sheet(cols * tileW, rows * tileH, QImage::Format_RGBA8888);
		sheet.fill(QColor(18, 18, 22, 255));
		QPainter painter(&sheet);

		QJsonArray tilesMeta;
		QImage prevTile;
		for (int i = 0; i < frameArr.size(); ++i)
		{
			const double frame = frameArr[i].toDouble(-1.0);
			if (!frameArr[i].isDouble() || !std::isfinite(frame) || frame < 0.0)
				return MakeTextResult("All frames must be nonnegative numbers.", true);
			QJsonObject rArgs{{"frame", frame}, {"width", tileW}, {"height", tileH}, {"renderer", renderer}, {"samples", samples}, {"fast_png", true}};
			if (args.contains("camera_save_id") && !args["camera_save_id"].toString().isEmpty())
				rArgs["camera_save_id"] = args["camera_save_id"].toString();
			QJsonObject rRes = ToolRenderCameraFrame(rArgs);
			if (rRes["isError"].toBool())
				return rRes;
			const QJsonArray content = rRes["content"].toArray();
			const QByteArray pngData = QByteArray::fromBase64(content[1].toObject()["data"].toString().toLatin1());
			QImage tile;
			if (!tile.loadFromData(pngData, "PNG"))
				return MakeTextResult("Failed to decode contact sheet tile PNG.", true);
			tile = tile.convertToFormat(QImage::Format_RGBA8888);

			const QString digest = QString::fromLatin1(QCryptographicHash::hash(pngData, QCryptographicHash::Sha256).toHex());
			double lumaSum = 0.0;
			double diffSum = 0.0;
			const int pxCount = tile.width() * tile.height();
			for (int y = 0; y < tile.height(); ++y)
			{
				const uchar* row = tile.constScanLine(y);
				const uchar* prow = prevTile.isNull() ? nullptr : prevTile.constScanLine(y);
				for (int x = 0; x < tile.width(); ++x, row += 4)
				{
					lumaSum += (0.2126 * row[0] + 0.7152 * row[1] + 0.0722 * row[2]) / 255.0;
					if (prow)
					{
						diffSum += (std::abs(int(row[0]) - int(prow[0])) + std::abs(int(row[1]) - int(prow[1])) + std::abs(int(row[2]) - int(prow[2]))) / (3.0 * 255.0);
						prow += 4;
					}
				}
			}
			const int col = i % cols, rowIdx = i / cols;
			const int ox = col * tileW, oy = rowIdx * tileH;
			painter.drawImage(ox, oy, tile);
			painter.fillRect(ox, oy, 76, 18, QColor(0, 0, 0, 170));
			painter.setPen(Qt::white);
			painter.drawText(ox + 5, oy + 13, QString("f%1").arg(frame, 0, 'f', frame == std::floor(frame) ? 0 : 1));

			QJsonObject tm{
				{"index", i}, {"frame", frame},
				{"rect", QJsonArray{ox, oy, tileW, tileH}},
				{"sha256", digest},
				{"mean_luma", pxCount > 0 ? lumaSum / pxCount : 0.0}
			};
			if (!prevTile.isNull() && pxCount > 0)
				tm["delta_from_prev_tile"] = diffSum / pxCount;
			tilesMeta.append(tm);
			prevTile = tile;
		}
		painter.end();

		QByteArray outPng;
		QBuffer buf(&outPng);
		if (!buf.open(QIODevice::WriteOnly) || !sheet.save(&buf, "png", 95))
			return MakeTextResult("Failed to encode contact sheet PNG.", true);
		const QString savePath = args["save_path"].toString().trimmed();
		if (!savePath.isEmpty())
		{
			if (!QDir().mkpath(QFileInfo(savePath).absolutePath()))
				return MakeTextResult("Failed to create contact sheet output directory.", true);
			QSaveFile f(savePath);
			if (!f.open(QIODevice::WriteOnly) || f.write(outPng) != outPng.size() || !f.commit())
				return MakeTextResult("Failed to save contact sheet PNG: " + savePath, true);
		}
		QJsonObject meta{
			{"width", sheet.width()}, {"height", sheet.height()},
			{"columns", cols}, {"rows", rows},
			{"tile_width", tileW}, {"tile_height", tileH},
			{"tiles", tilesMeta}, {"bytes", outPng.size()}
		};
		if (!savePath.isEmpty()) meta["saved_path"] = savePath;
		QJsonArray outContent;
		outContent.append(QJsonObject{{"type", "text"}, {"text", QString::fromUtf8(QJsonDocument(meta).toJson(QJsonDocument::Compact))}});
		outContent.append(QJsonObject{{"type", "image"}, {"mimeType", "image/png"}, {"data", QString::fromLatin1(outPng.toBase64())}});
		return QJsonObject{{"content", outContent}, {"isError", false}};
	}

	QJsonObject McpServer::ToolProjectCheckpoint(const QJsonObject& args)
	{
		const QString action = args["action"].toString().trimmed().toLower();
		const QString projFolder = global::_app->project_folder.QStr();
		if (projFolder.isEmpty() || !QDir(projFolder).exists())
			return MakeTextResult("Open or create a saved project before using project_checkpoint.", true);
		const QDir cpDir(QDir(projFolder).filePath(".checkpoints"));
		auto validName = [](const QString& n) {
			if (n.isEmpty() || n.size() > 64) return false;
			for (QChar ch : n)
				if (!ch.isLetterOrNumber() && ch != '_' && ch != '-') return false;
			return true;
		};
		if (action == "list")
		{
			QJsonArray items;
			if (cpDir.exists())
			{
				for (const QFileInfo& fi : cpDir.entryInfoList(QStringList{"*.miproject"}, QDir::Files, QDir::Name))
				{
					QJsonObject entry{{"name", fi.completeBaseName()}, {"path", fi.absoluteFilePath()}, {"bytes", fi.size()}};
					QFile mf(cpDir.filePath(fi.completeBaseName() + ".meta.json"));
					if (mf.open(QIODevice::ReadOnly))
					{
						const QJsonObject m = QJsonDocument::fromJson(mf.readAll()).object();
						for (auto it = m.constBegin(); it != m.constEnd(); ++it)
							entry[it.key()] = it.value();
					}
					items.append(entry);
				}
			}
			return MakeJsonResult(QJsonObject{{"checkpoints", items}});
		}
		const QString name = args["name"].toString().trimmed();
		if (!validName(name))
			return MakeTextResult("Checkpoint name must be 1-64 alphanumeric, underscore, or hyphen characters.", true);
		const QString cpPath = cpDir.filePath(name + ".miproject");
		const QString metaPath = cpDir.filePath(name + ".meta.json");

		if (action == "save")
		{
			if (!QDir().mkpath(cpDir.absolutePath()))
				return MakeTextResult("Could not create .checkpoints directory.", true);
			const auto prevChanged = global::_app->project_changed;
			const auto prevRecent = global::_app->recent_add_wait;
			const BoolType saved = project_save(ScopeAny(global::_app->id), StringType(cpPath));
			global::_app->project_changed = prevChanged;
			global::_app->recent_add_wait = prevRecent;
			if (!saved)
				return MakeTextResult("Failed to save checkpoint: " + name, true);
			QFile f(cpPath);
			if (!f.open(QIODevice::ReadOnly))
				return MakeTextResult("Could not read back saved checkpoint.", true);
			const QByteArray bytes = f.readAll();
			const QString sha = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
			int tlCount = 0;
			if (List* tls = FindList(global::_app->project_timeline_list))
				tlCount = int(tls->vec.size());
			QJsonObject meta{
				{"name", name}, {"path", cpPath}, {"bytes", bytes.size()},
				{"sha256", sha}, {"timeline_count", tlCount},
				{"timeline_marker", global::_app->timeline_marker.ToReal()},
				{"created_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}
			};
			QSaveFile mf(metaPath);
			if (mf.open(QIODevice::WriteOnly))
			{
				mf.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
				mf.commit();
			}
			return MakeJsonResult(meta);
		}
		if (action == "restore")
		{
			if (!QFileInfo::exists(cpPath))
				return MakeTextResult("Checkpoint not found: " + name, true);
			QFile f(cpPath);
			if (!f.open(QIODevice::ReadOnly))
				return MakeTextResult("Could not open checkpoint: " + name, true);
			const QString actualSha = QString::fromLatin1(QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256).toHex());
			QFile mf(metaPath);
			if (mf.open(QIODevice::ReadOnly))
			{
				const QString expectedSha = QJsonDocument::fromJson(mf.readAll()).object()["sha256"].toString();
				if (!expectedSha.isEmpty() && expectedSha != actualSha)
					return MakeTextResult("Checkpoint integrity mismatch (SHA-256 verification failed).", true);
			}
			const BoolType ok = project_load(ScopeAny(global::_app->id), StringType(cpPath));
			if (!ok)
				return MakeTextResult("Failed to load checkpoint: " + name, true);
			return MakeJsonResult(QJsonObject{{"restored", true}, {"name", name}, {"sha256", actualSha}});
		}
		if (action == "delete")
		{
			if (!QFileInfo::exists(cpPath))
				return MakeTextResult("Checkpoint not found: " + name, true);
			QFile::remove(cpPath);
			QFile::remove(metaPath);
			return MakeJsonResult(QJsonObject{{"deleted", true}, {"name", name}});
		}
		return MakeTextResult("Unknown project_checkpoint action: " + action, true);
	}

	QJsonObject McpServer::ToolListMotionPresets()
	{
		QJsonArray items;
		for (const auto& p : Animation::BuiltinMotionPresets())
		{
			items.append(QJsonObject{
				{"id", QString::fromLatin1(p.id)},
				{"name", QString::fromLatin1(p.name)},
				{"description", QString::fromLatin1(p.description)},
				{"length_frames", p.lengthFrames},
				{"tempo", p.tempo},
				{"default_stride_per_cycle", p.defaultStridePerCycle},
				{"keyframe_count", int(p.keys.size())}
			});
		}
		return MakeJsonResult(QJsonObject{{"presets", items}});
	}

	QJsonObject McpServer::ToolApplyMotionPreset(const QJsonObject& args)
	{
		obj_timeline* root = FindTimelineBySaveId(args["save_id"].toString());
		if (!root)
			return MakeTextResult("Character/rig root timeline not found.", true);
		const auto* preset = Animation::FindMotionPreset(args["preset_id"].toString().trimmed());
		if (!preset)
			return MakeTextResult("Unknown motion preset: " + args["preset_id"].toString(), true);
		const double startFrame = std::max(0.0, args["start_frame"].toDouble(0.0));
		const int cycles = std::clamp(args["cycles"].toInt(1), 1, 32);
		const double speed = std::clamp(args["speed_scale"].toDouble(1.0), 0.25, 4.0);
		const double amp = std::clamp(args["amplitude_scale"].toDouble(1.0), 0.1, 3.0);
		const bool applyStride = args["apply_root_stride"].toBool(false);

		QMap<QString, QString> partSaveIds;
		partSaveIds[""] = root->save_id.ToStr().QStr();
		withAll (obj_timeline, noone)
		{
			if (self->part_of == root->id)
			{
				const QString partName = self->model_part_name.ToStr().QStr().toLower();
				if (!partName.isEmpty())
					partSaveIds[partName] = self->save_id.ToStr().QStr();
			}
		}

		int authored = 0;
		const double cycleLen = preset->lengthFrames / speed;
		for (int c = 0; c < cycles; ++c)
		{
			const double cycleStart = startFrame + c * cycleLen;
			for (const auto& k : preset->keys)
			{
				if (c > 0 && k.frame == 0.0) continue; // avoid duplicating seam frame
				const QString targetId = partSaveIds.value(QString::fromLatin1(k.part).toLower());
				if (targetId.isEmpty()) continue;
				QJsonObject scaled;
				for (auto it = k.values.constBegin(); it != k.values.constEnd(); ++it)
					scaled[it.key()] = it.value().isDouble() ? QJsonValue(it.value().toDouble() * amp) : it.value();
				const double frame = std::round(cycleStart + k.frame / speed);
				QJsonObject r = ToolAddKeyframe(QJsonObject{{"save_id", targetId}, {"frame", frame}, {"values", scaled}});
				if (!r["isError"].toBool()) ++authored;
			}
		}
		if (applyStride && preset->defaultStridePerCycle > 0.0)
		{
			const double baseY = root->value.Value(e_value_POS_Y).ToReal();
			const double endF = std::round(startFrame + cycles * cycleLen);
			ToolAddKeyframe(QJsonObject{{"save_id", root->save_id.ToStr().QStr()}, {"frame", std::round(startFrame)}, {"values", QJsonObject{{"POS_Y", baseY}, {"TRANSITION", "linear"}}}});
			ToolAddKeyframe(QJsonObject{{"save_id", root->save_id.ToStr().QStr()}, {"frame", endF}, {"values", QJsonObject{{"POS_Y", baseY + preset->defaultStridePerCycle * cycles}, {"TRANSITION", "linear"}}}});
		}
		return MakeJsonResult(QJsonObject{
			{"save_id", root->save_id.ToStr().QStr()},
			{"preset_id", QString::fromLatin1(preset->id)},
			{"cycles", cycles}, {"start_frame", startFrame},
			{"end_frame", std::round(startFrame + cycles * cycleLen)},
			{"keyframes_authored", authored}
		});
	}

	QJsonObject McpServer::ToolCheckCameraVisibility(const QJsonObject& args)
	{
		obj_timeline* cam = FindTimelineBySaveId(args["camera_save_id"].toString());
		obj_timeline* target = FindTimelineBySaveId(args["target_save_id"].toString());
		if (!cam || !target)
			return MakeTextResult("camera_save_id and target_save_id must exist.", true);
		const Render::Vec3d camPos{cam->world_pos.Value(X_).ToReal(), cam->world_pos.Value(Y_).ToReal(), cam->world_pos.Value(Z_).ToReal()};
		auto makeBox = [](obj_timeline* tl, const std::array<double, 3>& baseHalf) -> Render::Box3D {
			const double sx = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_X).ToReal()));
			const double sy = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_Y).ToReal()));
			const double sz = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_Z).ToReal()));
			const double hx = baseHalf[0] * sx, hy = baseHalf[1] * sy, hz = baseHalf[2] * sz;
			const double cx = tl->world_pos.Value(X_).ToReal();
			const double cy = tl->world_pos.Value(Y_).ToReal();
			const double cz = tl->world_pos.Value(Z_).ToReal();
			return { tl->save_id.ToStr().ToStdString(), {cx - hx, cy - hy, cz - hz}, {cx + hx, cy + hy, cz + hz} };
		};
		std::array<double, 3> tgtHalf{6.0, 6.0, 16.0};
		if (args["half_extents"].isArray() && args["half_extents"].toArray().size() == 3)
		{
			const auto a = args["half_extents"].toArray();
			tgtHalf = { std::max(0.1, a[0].toDouble(6.0)), std::max(0.1, a[1].toDouble(6.0)), std::max(0.1, a[2].toDouble(16.0)) };
		}
		const auto targetBox = makeBox(target, tgtHalf);
		std::vector<Render::Box3D> blockers;
		withAll (obj_timeline, noone)
		{
			if (self->id == cam->id || self->id == target->id || self->part_of == target->id || self->hide > 0)
				continue;
			if (type_is_shape(self->type) || self->type == e_tl_type_BLOCK || self->type == e_tl_type_SCENERY)
				blockers.push_back(makeBox(ObjTypeOpt(obj_timeline, self->id), {8.0, 8.0, 8.0}));
		}
		const auto occ = Render::CheckBoxOcclusion(camPos, targetBox, blockers);
		QJsonArray occIds;
		for (const auto& s : occ.occluderIds)
			occIds.append(QString::fromStdString(s));
		return MakeJsonResult(QJsonObject{
			{"camera_save_id", cam->save_id.ToStr().QStr()},
			{"target_save_id", target->save_id.ToStr().QStr()},
			{"occluded", occ.occluded},
			{"visibility_fraction", occ.visibilityFraction},
			{"occluder_save_ids", occIds}
		});
	}

	QJsonObject McpServer::ToolCheckShotContinuity(const QJsonObject& args)
	{
		obj_timeline* subA = FindTimelineBySaveId(args["subject_a_save_id"].toString());
		obj_timeline* subB = FindTimelineBySaveId(args["subject_b_save_id"].toString());
		obj_timeline* camA = FindTimelineBySaveId(args["camera_a_save_id"].toString());
		obj_timeline* camB = FindTimelineBySaveId(args["camera_b_save_id"].toString());
		if (!subA || !subB || !camA || !camB)
			return MakeTextResult("All four timeline save_ids must exist.", true);
		auto wp = [](obj_timeline* tl) -> Render::Vec3d {
			return {tl->world_pos.Value(X_).ToReal(), tl->world_pos.Value(Y_).ToReal(), tl->world_pos.Value(Z_).ToReal()};
		};
		const auto res = Render::Check180DegreeRule(wp(subA), wp(subB), wp(camA), wp(camB));
		return MakeJsonResult(QJsonObject{
			{"crossed_180_axis", res.crossed180Axis},
			{"camera_angle_change_deg", res.cameraAngleChangeDeg},
			{"side_shot_a", res.sideShotA},
			{"side_shot_b", res.sideShotB}
		});
	}

	QJsonObject McpServer::ToolProductionManifest(const QJsonObject& args)
	{
		const QString projFolder = global::_app->project_folder.QStr();
		if (projFolder.isEmpty() || !QDir(projFolder).exists())
			return MakeTextResult("Open or create a saved project before using production_manifest.", true);
		const QString path = QDir(projFolder).filePath("production_manifest.json");
		const QString action = args["action"].toString().trimmed().toLower();
		auto readManifest = [&]() -> QJsonObject {
			QFile f(path);
			if (!f.open(QIODevice::ReadOnly))
				return QJsonObject{{"version", 1}, {"title", global::_app->project_name.ToStr().QStr()}, {"shots", QJsonArray{}}};
			return QJsonDocument::fromJson(f.readAll()).object();
		};
		auto writeManifest = [&](const QJsonObject& m, QString& err) -> bool {
			if (!Mcp::ValidateProductionManifest(m, err))
				return false;
			QSaveFile f(path);
			if (!f.open(QIODevice::WriteOnly)) { err = "could not open manifest for writing"; return false; }
			const QByteArray bytes = QJsonDocument(m).toJson(QJsonDocument::Indented);
			if (f.write(bytes) != bytes.size() || !f.commit()) { err = "could not commit manifest"; return false; }
			return true;
		};
		if (action == "get")
			return MakeJsonResult(QJsonObject{{"path", path}, {"manifest", readManifest()}});
		if (action == "set")
		{
			QString err;
			if (!writeManifest(args["manifest"].toObject(), err))
				return MakeTextResult(err, true);
			return MakeJsonResult(QJsonObject{{"saved", true}, {"path", path}});
		}
		if (action == "add_shot")
		{
			QJsonObject m = readManifest();
			QJsonArray shots = m["shots"].toArray();
			shots.append(args["shot"].toObject());
			m["shots"] = shots;
			QString err;
			if (!writeManifest(m, err))
				return MakeTextResult(err, true);
			return MakeJsonResult(QJsonObject{{"saved", true}, {"shot_count", shots.size()}, {"path", path}});
		}
		if (action == "update_shot_status")
		{
			const QString sid = args["shot_id"].toString().trimmed();
			const QString st = args["review_status"].toString().trimmed();
			QJsonObject m = readManifest();
			QJsonArray shots = m["shots"].toArray();
			bool found = false;
			for (int i = 0; i < shots.size(); ++i)
			{
				QJsonObject s = shots[i].toObject();
				if (s["id"].toString() == sid)
				{
					s["review_status"] = st;
					shots[i] = s;
					found = true;
					break;
				}
			}
			if (!found) return MakeTextResult("Shot not found: " + sid, true);
			m["shots"] = shots;
			QString err;
			if (!writeManifest(m, err))
				return MakeTextResult(err, true);
			return MakeJsonResult(QJsonObject{{"updated", true}, {"shot_id", sid}, {"review_status", st}});
		}
		return MakeTextResult("Unknown production_manifest action: " + action, true);
	}

	QJsonObject McpServer::ToolCompileShaderGraphIr(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineBySaveId(args["save_id"].toString());
		if (!tl || !MaterialGraph::Supports(tl) || !tl->materialGraph || !tl->materialGraph->compiled)
			return MakeTextResult("Shape timeline with a committed material graph is required.", true);
		const QString target = args["target"].toString("both").trimmed().toLower();
		const bool verifyGpu = args["verify_gpu"].toBool(true);
		const std::string glslIr = MaterialGraph::CompileGraphToShader(*tl->materialGraph->compiled, MaterialGraph::ShaderTarget::Glsl330);
		const std::string hlslIr = MaterialGraph::CompileGraphToShader(*tl->materialGraph->compiled, MaterialGraph::ShaderTarget::HlslSm5);
		QJsonObject out{{"save_id", tl->save_id.ToStr().QStr()}};
		if (target == "glsl" || target == "both")
			out["glsl"] = QString::fromStdString(glslIr);
		if (target == "hlsl" || target == "both")
			out["hlsl"] = QString::fromStdString(hlslIr);
		if (verifyGpu)
		{
			bool ok = false;
			QString backend = "none";
			QString logText;
		#if OS_WINDOWS
			if (IS_D3D11)
			{
				backend = "d3d11";
				const std::string fullHlsl = hlslIr +
					"\nfloat4 main(float2 vUv : TEXCOORD0) : SV_TARGET {\n"
					"    float3 c; float r, m, e;\n"
					"    eval_material_graph(vUv, c, r, m, e);\n"
					"    return float4(c + e * 0.001 + r * 0.001 + m * 0.001, 1.0);\n"
					"}\n";
				ID3DBlob* blob = nullptr;
				ID3DBlob* errs = nullptr;
				const HRESULT hr = D3DCompile(fullHlsl.c_str(), fullHlsl.size(), nullptr, nullptr, nullptr,
					"main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &blob, &errs);
				ok = SUCCEEDED(hr) && blob != nullptr;
				if (errs)
					logText = QString::fromUtf8(static_cast<const char*>(errs->GetBufferPointer()), int(errs->GetBufferSize()));
				if (errs) errs->Release();
				if (blob) blob->Release();
			}
			else
		#endif
			if (IS_OPENGL)
			{
				backend = "opengl";
				if (QOpenGLContext::currentContext() || (GFX && GFX->glContext))
				{
					const QString fullGlsl = QString::fromLatin1("#version 120\n") +
						QString::fromStdString(glslIr) +
						QString::fromLatin1(
							"\nvoid main() {\n"
							"    vec3 c; float r, m, e;\n"
							"    eval_material_graph(vec2(0.5, 0.5), c, r, m, e);\n"
							"    gl_FragColor = vec4(c + vec3(e * 0.001 + r * 0.001 + m * 0.001), 1.0);\n"
							"}\n");
					QOpenGLShader shader(QOpenGLShader::Fragment);
					ok = shader.compileSourceCode(fullGlsl);
					logText = shader.log();
				}
				else
					logText = "No active OpenGL context";
			}
			out["gpu_verified"] = ok;
			out["gpu_backend"] = backend;
			if (!logText.isEmpty())
				out["gpu_log"] = logText;
		}
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolValidateRigDag(const QJsonObject& args)
	{
		QSet<QString> filter;
		if (args.contains("save_ids") && args["save_ids"].isArray())
		{
			for (const auto& v : args["save_ids"].toArray())
				filter.insert(v.toString().trimmed());
		}

		std::map<std::string, std::vector<std::string>> deps;
		int edgeCount = 0;
		auto addEdge = [&](const std::string& from, const VarType& targetRef) {
			if (targetRef == null_ || targetRef == global::_app->id) return;
			if (auto* dep = ObjTypeOpt(obj_timeline, targetRef.ToInt()))
			{
				const std::string to = dep->save_id.ToStr().QStr().toStdString();
				if (!to.empty())
				{
					deps[from].push_back(to);
					if (deps.find(to) == deps.end()) deps[to] = {};
					++edgeCount;
				}
			}
		};

		const int constraintChannels[] = {
			e_value_IK_TARGET, e_value_IK_TARGET_ANGLE, e_value_LOOK_AT_TARGET,
			e_value_PATH_OBJ, e_value_BEND_IK_TARGET
		};

		withAll(obj_timeline, noone)
		{
			obj_timeline* tl = ObjTypeOpt(obj_timeline, self->id);
			if (!tl) continue;
			const QString sid = tl->save_id.ToStr().QStr();
			if (!filter.isEmpty() && !filter.contains(sid)) continue;
			const std::string node = sid.toStdString();
			if (deps.find(node) == deps.end()) deps[node] = {};
			addEdge(node, tl->parent);
			for (int ch : constraintChannels)
				addEdge(node, tl->value.Value(ch));
		}

		const auto res = Animation::ValidateConstraintDag(deps);
		QJsonArray orderArr, cycleArr;
		for (const auto& s : res.order) orderArr.append(QString::fromStdString(s));
		for (const auto& s : res.cycleNodes) cycleArr.append(QString::fromStdString(s));
		return MakeJsonResult(QJsonObject{
			{"valid", res.valid},
			{"node_count", int(deps.size())},
			{"edge_count", edgeCount},
			{"evaluation_order", orderArr},
			{"cycle_nodes", cycleArr}
		});
	}

	QJsonObject McpServer::ToolApplySpringDynamics(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image" ||
			global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish active exports before applying spring dynamics.", true);
		obj_timeline* tl = FindTimelineBySaveId(args["save_id"].toString());
		if (!tl) return MakeTextResult("Timeline not found.", true);
		obj_timeline* driver = tl;
		if (args.contains("target_save_id") && !args["target_save_id"].toString().trimmed().isEmpty())
		{
			driver = FindTimelineBySaveId(args["target_save_id"].toString());
			if (!driver) return MakeTextResult("Driver target timeline not found.", true);
		}
		else if (tl->parent != global::_app->id)
		{
			if (auto* p = ObjTypeOpt(obj_timeline, tl->parent.ToInt()))
				driver = p;
		}
		const double sf = args["start_frame"].toDouble(-1.0);
		const double ef = args["end_frame"].toDouble(-1.0);
		const double step = std::max(0.25, args["step"].toDouble(1.0));
		if (!std::isfinite(sf) || !std::isfinite(ef) || sf < 0.0 || ef <= sf)
			return MakeTextResult("Provide valid start_frame < end_frame.", true);
		const QString mode = args["mode"].toString("position").trimmed().toLower();
		if (mode != "position" && mode != "rotation_lag")
			return MakeTextResult("mode must be 'position' or 'rotation_lag'.", true);

		QVector<double> frames;
		for (double f = sf; f <= ef + 1e-6 && frames.size() < 240; f += step)
			frames.push_back(f);
		if (frames.size() < 2)
			return MakeTextResult("Frame range must produce at least 2 samples.", true);

		auto* app = global::_app;
		const VarType prevMarker = app->timeline_marker;
		const VarType prevMarkerPrev = app->timeline_marker_previous;
		VarType savedEnv = null_;
		std::vector<std::array<double, 3>> driverPos;
		driverPos.reserve(frames.size());
		{
			auto restore = qScopeGuard([&]() {
				app->timeline_marker = prevMarker;
				app_update_animate(ScopeAny(app->id), true, savedEnv, true);
				app->timeline_marker_previous = prevMarkerPrev;
			});
			for (int i = 0; i < frames.size(); ++i)
			{
				app->timeline_marker = frames[i];
				VarType env = app_update_animate(ScopeAny(app->id), true, savedEnv, true);
				if (i == 0) savedEnv = env;
				driverPos.push_back({
					driver->world_pos.Value(X_).ToReal(),
					driver->world_pos.Value(Y_).ToReal(),
					driver->world_pos.Value(Z_).ToReal()
				});
			}
		}

		const double fps = std::max(1.0, app->project_tempo.ToReal());
		Animation::SpringConfig cfg;
		cfg.stiffness = std::max(0.1, args["stiffness"].toDouble(40.0));
		cfg.damping = std::max(0.0, args["damping"].toDouble(6.0));
		cfg.gravity = args["gravity"].toDouble(-9.8);
		cfg.dt = step / fps;
		cfg.substeps = std::clamp(args["substeps"].toInt(4), 1, 32);
		const double gain = args["gain"].toDouble(1.5);

		const auto simulated = Animation::SimulateSpringFollower(driverPos, cfg);
		int keysWritten = 0;
		double maxDisplacement = 0.0;
		const QString sid = tl->save_id.ToStr().QStr();
		for (int i = 0; i < frames.size() && i < int(simulated.size()); ++i)
		{
			const double dx = simulated[i][0] - driverPos[i][0];
			const double dy = simulated[i][1] - driverPos[i][1];
			const double dz = simulated[i][2] - driverPos[i][2];
			maxDisplacement = std::max(maxDisplacement, std::sqrt(dx * dx + dy * dy + dz * dz));
			QJsonObject vals;
			if (mode == "position")
			{
				vals["POS_X"] = simulated[i][0];
				vals["POS_Y"] = simulated[i][1];
				vals["POS_Z"] = simulated[i][2];
			}
			else
			{
				vals["ROT_X"] = std::clamp(dy * gain, -85.0, 85.0);
				vals["ROT_Y"] = std::clamp(-dx * gain, -85.0, 85.0);
				vals["ROT_Z"] = std::clamp(dz * gain * 0.5, -85.0, 85.0);
			}
			QJsonObject r = ToolAddKeyframe(QJsonObject{{"save_id", sid}, {"frame", frames[i]}, {"values", vals}});
			if (!r["isError"].toBool()) ++keysWritten;
		}
		return MakeJsonResult(QJsonObject{
			{"save_id", sid},
			{"driver_save_id", driver->save_id.ToStr().QStr()},
			{"mode", mode},
			{"keyframes_written", keysWritten},
			{"max_displacement", maxDisplacement}
		});
	}

	QJsonObject McpServer::ToolLockFootContact(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image" ||
			global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish active exports before locking foot contact.", true);
		obj_timeline* tl = FindTimelineBySaveId(args["save_id"].toString());
		if (!tl) return MakeTextResult("Timeline not found.", true);
		const double sf = args["start_frame"].toDouble(-1.0);
		const double ef = args["end_frame"].toDouble(-1.0);
		const double step = std::max(0.25, args["step"].toDouble(1.0));
		if (!std::isfinite(sf) || !std::isfinite(ef) || sf < 0.0 || ef <= sf)
			return MakeTextResult("Provide valid start_frame < end_frame.", true);

		double groundZ = args["ground_z"].toDouble(0.0);
		if (args.contains("ground_save_id") && !args["ground_save_id"].toString().trimmed().isEmpty())
		{
			obj_timeline* g = FindTimelineBySaveId(args["ground_save_id"].toString());
			if (!g) return MakeTextResult("Ground object timeline not found.", true);
			groundZ = g->world_pos.Value(Z_).ToReal() + std::max(0.0, g->value.Value(e_value_SCA_Z).ToReal()) * 8.0;
		}
		const double footOffset = args["foot_offset"].toDouble(0.0);
		const double targetZ = groundZ + footOffset;
		const double blendFrames = std::max(0.0, args["blend_frames"].toDouble(0.0));

		QVector<double> frames;
		for (double f = sf; f <= ef + 1e-6 && frames.size() < 240; f += step)
			frames.push_back(f);
		if (frames.size() < 2)
			return MakeTextResult("Frame range must produce at least 2 samples.", true);

		auto* app = global::_app;
		const VarType prevMarker = app->timeline_marker;
		const VarType prevMarkerPrev = app->timeline_marker_previous;
		VarType savedEnv = null_;
		QVector<std::array<double, 3>> origPos;
		origPos.reserve(frames.size());
		{
			auto restore = qScopeGuard([&]() {
				app->timeline_marker = prevMarker;
				app_update_animate(ScopeAny(app->id), true, savedEnv, true);
				app->timeline_marker_previous = prevMarkerPrev;
			});
			for (int i = 0; i < frames.size(); ++i)
			{
				app->timeline_marker = frames[i];
				VarType env = app_update_animate(ScopeAny(app->id), true, savedEnv, true);
				if (i == 0) savedEnv = env;
				origPos.push_back({
					tl->value.Value(e_value_POS_X).ToReal(),
					tl->value.Value(e_value_POS_Y).ToReal(),
					tl->value.Value(e_value_POS_Z).ToReal()
				});
			}
		}

		const double plantX = origPos[0][0];
		const double plantY = origPos[0][1];
		int keysWritten = 0;
		const QString sid = tl->save_id.ToStr().QStr();
		for (int i = 0; i < frames.size(); ++i)
		{
			double w = 1.0;
			if (blendFrames > 0.0)
			{
				const double distStart = frames[i] - sf;
				const double distEnd = ef - frames[i];
				const double wIn = std::clamp(distStart / blendFrames, 0.0, 1.0);
				const double wOut = std::clamp(distEnd / blendFrames, 0.0, 1.0);
				w = std::min(wIn, wOut);
			}
			QJsonObject vals{
				{"POS_X", origPos[i][0] + (plantX - origPos[i][0]) * w},
				{"POS_Y", origPos[i][1] + (plantY - origPos[i][1]) * w},
				{"POS_Z", origPos[i][2] + (targetZ - origPos[i][2]) * w}
			};
			QJsonObject r = ToolAddKeyframe(QJsonObject{{"save_id", sid}, {"frame", frames[i]}, {"values", vals}});
			if (!r["isError"].toBool()) ++keysWritten;
		}
		return MakeJsonResult(QJsonObject{
			{"save_id", sid},
			{"plant_x", plantX},
			{"plant_y", plantY},
			{"target_z", targetZ},
			{"keyframes_written", keysWritten}
		});
	}

	QJsonObject McpServer::ToolAnalyzeMotionClearance(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image" ||
			global::_app->timeline_playing)
			return MakeTextResult("Pause playback and finish active exports before analyzing clearance.", true);
		const QJsonArray subArr = args["save_ids"].toArray();
		if (subArr.isEmpty() || subArr.size() > 32)
			return MakeTextResult("save_ids must contain 1 to 32 timeline IDs.", true);
		QVector<obj_timeline*> subjects, obstacles;
		for (const auto& v : subArr)
		{
			obj_timeline* tl = FindTimelineBySaveId(v.toString().trimmed());
			if (!tl) return MakeTextResult("Timeline not found: " + v.toString(), true);
			subjects.push_back(tl);
		}
		const bool hasExplicitObstacles = args.contains("obstacle_save_ids") && args["obstacle_save_ids"].isArray() && !args["obstacle_save_ids"].toArray().isEmpty();
		if (hasExplicitObstacles)
		{
			for (const auto& v : args["obstacle_save_ids"].toArray())
			{
				obj_timeline* tl = FindTimelineBySaveId(v.toString().trimmed());
				if (!tl) return MakeTextResult("Obstacle timeline not found: " + v.toString(), true);
				obstacles.push_back(tl);
			}
		}
		const double sf = args["start_frame"].toDouble(-1.0);
		const double ef = args["end_frame"].toDouble(-1.0);
		const double step = std::max(0.25, args["step"].toDouble(1.0));
		const double baseHalf = std::max(0.1, args["half_extent"].toDouble(8.0));
		if (!std::isfinite(sf) || !std::isfinite(ef) || sf < 0.0 || ef <= sf)
			return MakeTextResult("Provide valid start_frame < end_frame.", true);

		QVector<double> frames;
		for (double f = sf; f <= ef + 1e-6 && frames.size() < 128; f += step)
			frames.push_back(f);
		if (frames.isEmpty())
			return MakeTextResult("No frames to analyze.", true);

		auto makeAabb = [&](obj_timeline* tl) {
			const double x = tl->world_pos.Value(X_).ToReal();
			const double y = tl->world_pos.Value(Y_).ToReal();
			const double z = tl->world_pos.Value(Z_).ToReal();
			const double hx = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_X).ToReal())) * baseHalf;
			const double hy = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_Y).ToReal())) * baseHalf;
			const double hz = std::max(0.1, std::abs(tl->value.Value(e_value_SCA_Z).ToReal())) * baseHalf;
			return Animation::Aabb3D{{x - hx, y - hy, z - hz}, {x + hx, y + hy, z + hz}};
		};

		auto* app = global::_app;
		const VarType prevMarker = app->timeline_marker;
		const VarType prevMarkerPrev = app->timeline_marker_previous;
		const VarType prevChanged = app->project_changed;
		VarType savedEnv = null_;
		auto restore = qScopeGuard([&]() {
			app->timeline_marker = prevMarker;
			app_update_animate(ScopeAny(app->id), true, savedEnv, true);
			app->timeline_marker_previous = prevMarkerPrev;
			app->project_changed = prevChanged;
		});

		QJsonArray penetrations;
		double maxPen = 0.0;
		for (int fi = 0; fi < frames.size(); ++fi)
		{
			app->timeline_marker = frames[fi];
			VarType env = app_update_animate(ScopeAny(app->id), true, savedEnv, true);
			if (fi == 0) savedEnv = env;

			if (hasExplicitObstacles)
			{
				for (obj_timeline* a : subjects)
				{
					const auto boxA = makeAabb(a);
					for (obj_timeline* b : obstacles)
					{
						if (a == b) continue;
						const double d = boxA.PenetrationDepth(makeAabb(b));
						if (d > 1e-6)
						{
							maxPen = std::max(maxPen, d);
							penetrations.append(QJsonObject{
								{"frame", frames[fi]},
								{"a_save_id", a->save_id.ToStr().QStr()},
								{"b_save_id", b->save_id.ToStr().QStr()},
								{"depth", d}
							});
						}
					}
				}
			}
			else
			{
				for (int i = 0; i < subjects.size(); ++i)
				{
					const auto boxA = makeAabb(subjects[i]);
					for (int j = i + 1; j < subjects.size(); ++j)
					{
						const double d = boxA.PenetrationDepth(makeAabb(subjects[j]));
						if (d > 1e-6)
						{
							maxPen = std::max(maxPen, d);
							penetrations.append(QJsonObject{
								{"frame", frames[fi]},
								{"a_save_id", subjects[i]->save_id.ToStr().QStr()},
								{"b_save_id", subjects[j]->save_id.ToStr().QStr()},
								{"depth", d}
							});
						}
					}
				}
			}
		}

		return MakeJsonResult(QJsonObject{
			{"clear", penetrations.isEmpty()},
			{"max_penetration", maxPen},
			{"collision_count", penetrations.size()},
			{"penetrations", penetrations}
		});
	}

	QJsonObject McpServer::ToolConfigureAudioEnvelope(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineBySaveId(args["save_id"].toString());
		if (!tl || tl->type != e_tl_type_AUDIO_TRACK)
			return MakeTextResult("An existing audio track timeline save_id is required.", true);
		bool changed = false;
		if (args.contains("fade_in_seconds"))
		{
			const double v = args["fade_in_seconds"].toDouble(-1.0);
			if (!std::isfinite(v) || v < 0.0) return MakeTextResult("fade_in_seconds must be >= 0.", true);
			tl->audio_fade_in = v;
			changed = true;
		}
		if (args.contains("fade_out_seconds"))
		{
			const double v = args["fade_out_seconds"].toDouble(-1.0);
			if (!std::isfinite(v) || v < 0.0) return MakeTextResult("fade_out_seconds must be >= 0.", true);
			tl->audio_fade_out = v;
			changed = true;
		}
		if (args.contains("pan"))
		{
			const double v = args["pan"].toDouble(0.0);
			if (!std::isfinite(v) || v < -1.0 || v > 1.0) return MakeTextResult("pan must be in [-1, 1].", true);
			tl->audio_pan = v;
			changed = true;
		}
		if (args.contains("fade_curve"))
		{
			const QString c = args["fade_curve"].toString().trimmed().toLower();
			if (c == "linear") tl->audio_fade_curve = 0;
			else if (c == "equal_power") tl->audio_fade_curve = 1;
			else if (c == "s_curve") tl->audio_fade_curve = 2;
			else return MakeTextResult("fade_curve must be linear, equal_power, or s_curve.", true);
			changed = true;
		}
		if (changed)
			global::_app->project_changed = true;

		const QString curveName = tl->audio_fade_curve == 0 ? "linear" : (tl->audio_fade_curve == 2 ? "s_curve" : "equal_power");
		const auto panGains = AudioStereoPanGain(tl->audio_pan);
		return MakeJsonResult(QJsonObject{
			{"save_id", tl->save_id.ToStr().QStr()},
			{"fade_in_seconds", tl->audio_fade_in},
			{"fade_out_seconds", tl->audio_fade_out},
			{"pan", tl->audio_pan},
			{"fade_curve", curveName},
			{"left_gain", panGains.left},
			{"right_gain", panGains.right},
			{"changed", changed}
		});
	}

	QJsonObject McpServer::ToolEvaluatePhysicalLighting(const QJsonObject& args)
	{
		auto readVec3 = [](const QJsonValue& v, std::array<double, 3> def) -> std::array<double, 3> {
			const QJsonArray a = v.toArray();
			if (a.size() == 3)
				return {a[0].toDouble(def[0]), a[1].toDouble(def[1]), a[2].toDouble(def[2])};
			return def;
		};
		auto normalize3 = [](std::array<double, 3> v) -> std::array<double, 3> {
			const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
			return l > 1e-12 ? std::array<double, 3>{v[0] / l, v[1] / l, v[2] / l} : std::array<double, 3>{0.0, 0.0, 1.0};
		};

		std::array<double, 3> lightPos{0.0, 0.0, 40.0};
		double radiance = std::max(0.0, args["radiance"].toDouble(1.0));
		if (args.contains("light_save_id") && !args["light_save_id"].toString().trimmed().isEmpty())
		{
			obj_timeline* ltl = FindTimelineBySaveId(args["light_save_id"].toString());
			if (!ltl) return MakeTextResult("Light timeline not found.", true);
			lightPos = {ltl->world_pos.Value(X_).ToReal(), ltl->world_pos.Value(Y_).ToReal(), ltl->world_pos.Value(Z_).ToReal()};
			const double str = ltl->value.Value(e_value_LIGHT_STRENGTH).ToReal();
			if (str > 0.0 && !args.contains("radiance"))
				radiance = str;
		}
		const double radius = std::max(0.01, args["emitter_radius"].toDouble(4.0));
		const auto surfPos = readVec3(args["surface_pos"], {0.0, 0.0, 0.0});
		const auto surfNorm = normalize3(readVec3(args["surface_normal"], {0.0, 0.0, 1.0}));
		const std::array<double, 3> toLight{lightPos[0] - surfPos[0], lightPos[1] - surfPos[1], lightPos[2] - surfPos[2]};
		const double dist = std::sqrt(toLight[0] * toLight[0] + toLight[1] * toLight[1] + toLight[2] * toLight[2]);
		const auto lightDir = normalize3(toLight);
		const double nDotL = std::max(0.0, surfNorm[0] * lightDir[0] + surfNorm[1] * lightDir[1] + surfNorm[2] * lightDir[2]);
		const double irradiance = Render::AreaEmitterIrradiance(radiance, radius, dist, nDotL);
		const double penumbraDeg = Render::AreaPenumbraHalfAngleRad(radius, std::max(dist, 1e-4)) * (180.0 / Render::Pi);

		QJsonObject out{
			{"distance", dist},
			{"n_dot_l", nDotL},
			{"area_irradiance", irradiance},
			{"penumbra_half_angle_deg", penumbraDeg}
		};

		if (args.contains("volume_box") && args["volume_box"].isObject())
		{
			const QJsonObject vb = args["volume_box"].toObject();
			Render::LocalVolumeBox box;
			box.min = readVec3(vb["min"], {-20.0, -20.0, 0.0});
			box.max = readVec3(vb["max"], {20.0, 20.0, 40.0});
			box.sigmaA = std::max(0.0, vb["sigma_a"].toDouble(0.02));
			box.sigmaS = std::max(0.0, vb["sigma_s"].toDouble(0.08));
			box.anisotropyG = std::clamp(vb["anisotropy_g"].toDouble(0.4), -0.99, 0.99);
			const int steps = std::clamp(vb["steps"].toInt(64), 4, 256);
			const auto rayOrigin = readVec3(args["ray_origin"], {0.0, -60.0, 16.0});
			const auto rayDir = normalize3(readVec3(args["ray_dir"], {0.0, 1.0, 0.0}));
			const double rayDist = std::max(0.1, args["ray_distance"].toDouble(120.0));
			const auto vr = Render::IntegrateLocalVolumeRay(
				rayOrigin, rayDir, rayDist, box, lightDir, {radiance, radiance, radiance}, steps);
			out["volume"] = QJsonObject{
				{"transmittance", vr.transmittance},
				{"in_scattered", QJsonArray{vr.inScattered[0], vr.inScattered[1], vr.inScattered[2]}},
				{"steps_taken", vr.stepsTaken}
			};
		}
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolPlanWorldStreaming(const QJsonObject& args)
	{
		obj_timeline* cam = nullptr;
		if (args.contains("camera_save_id") && !args["camera_save_id"].toString().trimmed().isEmpty())
			cam = FindTimelineBySaveId(args["camera_save_id"].toString());
		else if (global::_app->timeline_camera != null_)
			cam = ObjTypeOpt(obj_timeline, global::_app->timeline_camera.ToInt());
		if (!cam)
		{
			withAll(obj_timeline, noone)
			{
				obj_timeline* tl = ObjTypeOpt(obj_timeline, self->id);
				if (tl && tl->type == e_tl_type_CAMERA) { cam = tl; break; }
			}
		}

		WorldLod::Vec3 camPos{0.0, 0.0, 64.0};
		WorldLod::Vec3 camFwd{0.0, 1.0, 0.0};
		double vfov = 45.0;
		double aspect = 16.0 / 9.0;
		if (cam)
		{
			camPos = {cam->world_pos.Value(X_).ToReal(), cam->world_pos.Value(Y_).ToReal(), cam->world_pos.Value(Z_).ToReal()};
			const double rx = cam->value.Value(e_value_ROT_X).ToReal() * (3.14159265358979323846 / 180.0);
			const double rz = cam->value.Value(e_value_ROT_Z).ToReal() * (3.14159265358979323846 / 180.0);
			camFwd = { -std::sin(rz) * std::cos(rx), std::cos(rz) * std::cos(rx), -std::sin(rx) };
			const double f = cam->value.Value(e_value_CAM_FOV).ToReal();
			if (f >= 5.0 && f <= 165.0) vfov = f;
		}

		const int radius = std::clamp(args["chunk_radius"].toInt(16), 1, 64);
		WorldLod::LodConfig cfg;
		cfg.lod0MaxDist = std::max(16.0, args["lod0_dist"].toDouble(128.0));
		cfg.lod1MaxDist = std::max(cfg.lod0MaxDist, args["lod1_dist"].toDouble(256.0));
		cfg.lod2MaxDist = std::max(cfg.lod1MaxDist, args["lod2_dist"].toDouble(512.0));
		cfg.maxRenderDist = std::max(cfg.lod2MaxDist, args["max_render_dist"].toDouble(1024.0));
		cfg.maxActiveChunks = std::size_t(std::clamp(args["max_active_chunks"].toInt(512), 1, 4096));

		const int centerCx = int(std::floor(camPos.x / 16.0));
		const int centerCz = int(std::floor(camPos.y / 16.0));
		std::vector<WorldLod::ChunkCoord> chunks;
		chunks.reserve(std::size_t((2 * radius + 1) * (2 * radius + 1)));
		for (int dx = -radius; dx <= radius; ++dx)
			for (int dz = -radius; dz <= radius; ++dz)
				chunks.push_back({centerCx + dx, centerCz + dz, -64, 320, WorldLod::LodLevel::Culled});

		const auto frustum = WorldLod::BuildCameraFrustum(camPos, camFwd, {0.0, 0.0, 1.0}, vfov, aspect, 1.0, cfg.maxRenderDist);
		const auto plan = WorldLod::ComputeStreamingPlan(chunks, camPos, frustum, cfg);

		return MakeJsonResult(QJsonObject{
			{"camera_save_id", cam ? cam->save_id.ToStr().QStr() : QString()},
			{"total_evaluated", qint64(plan.totalEvaluated)},
			{"active_chunks", qint64(plan.active.size())},
			{"frustum_culled", qint64(plan.frustumCulled)},
			{"distance_culled", qint64(plan.distanceCulled)},
			{"budget_culled", qint64(plan.budgetCulled)},
			{"lod_counts", QJsonArray{qint64(plan.lodCounts[0]), qint64(plan.lodCounts[1]), qint64(plan.lodCounts[2]), qint64(plan.lodCounts[3])}},
			{"estimated_vertex_ratio", plan.estimatedVertexRatio}
		});
	}

	QJsonObject McpServer::ToolListEnums()
	{
		auto listToArr = [](IntType listId) {
			QJsonArray a;
			if (List* l = FindList(listId))
				for (IntType i = 0; i < l->vec.size(); i++)
					a.append(l->vec[i].value.ToStr().QStr());
			return a;
		};
		QJsonObject out;
		out["e_tl_type"] = listToArr(global::tl_type_name_list);
		out["e_cam_fx"] = listToArr(global::camera_effect_name_list);
		out["e_modifier"] = listToArr(global::modifier_name_list);
		QJsonArray nativeValues = listToArr(global::value_name_list);
		if (!nativeValues.isEmpty())
			nativeValues.removeLast();
		out["e_value"] = nativeValues;
		out["transitions"] = listToArr(global::transition_list);
		return MakeJsonResult(out);
	}

	int McpServer::RunStdioBridge(quint16 port)
	{
		const QByteArray authToken = qgetenv(TokenEnv);
		if (!ValidConfiguredToken(authToken))
		{
			std::cerr << "MINEIMATOR_MCP_TOKEN is not a valid bearer token\n";
			return 1;
		}
		auto notification = [](const QJsonValue& value) {
			QJsonObject req = value.toObject();
			return ValidEnvelope(req) && !req.contains("id");
		};
		auto validReply = [](const QJsonValue& value) {
			QJsonObject obj = value.toObject();
			QJsonValue id = obj.value("id");
			if (obj["jsonrpc"].toString() != "2.0" || (!ValidId(id) && !id.isNull()) ||
				obj.contains("result") == obj.contains("error"))
				return false;
			if (obj.contains("result"))
				return ValidId(id) && obj["result"].isObject();
			QJsonObject err = obj["error"].toObject();
			return err["code"].isDouble() && std::floor(err["code"].toDouble()) == err["code"].toDouble() &&
				err["message"].isString();
		};
		auto write = [](const QByteArray& bytes) {
			std::cout << bytes.toStdString() << '\n' << std::flush;
		};

		std::string line;
		while (std::getline(std::cin, line))
		{
			if (line.empty())
				continue;
			if (line.size() > McpHttp::MaxBodyBytes)
			{
				write(QJsonDocument(MakeRpcError(QJsonValue(), -32001, "MCP request too large")).toJson(QJsonDocument::Compact));
				continue;
			}
			QByteArray body = QByteArray::fromStdString(line);
			QJsonDocument req = QJsonDocument::fromJson(body);
			bool onlyNotifications = notification(req.object());
			if (req.isArray() && !req.array().isEmpty())
			{
				onlyNotifications = true;
				for (const QJsonValue& value : req.array())
					onlyNotifications = onlyNotifications && notification(value);
			}
			auto bridgeError = [&](const QString& message) {
				if (req.isArray())
				{
					QJsonArray errors;
					for (const QJsonValue& value : req.array())
						if (!notification(value))
							errors.append(MakeRpcError(value.toObject()["id"], -32001, message));
					if (!errors.isEmpty())
						write(QJsonDocument(errors).toJson(QJsonDocument::Compact));
					else if (req.array().isEmpty())
						write(QJsonDocument(MakeRpcError(QJsonValue(), -32001, message)).toJson(QJsonDocument::Compact));
				}
				else if (!notification(req.object()))
					write(QJsonDocument(MakeRpcError(req.object()["id"], -32001, message)).toJson(QJsonDocument::Compact));
			};

			QTcpSocket sock;
			sock.setReadBufferSize(McpHttp::MaxReplyBytes + McpHttp::MaxHeaderBytes + 1);
			sock.connectToHost(QHostAddress::LocalHost, port);
			if (!sock.waitForConnected(3000))
			{
				bridgeError(QString("Mine-imator MCP server is not running on 127.0.0.1:%1. Start Mine-imator first.").arg(port));
				continue;
			}

			QByteArray httpReq;
			httpReq += "POST /mcp HTTP/1.1\r\n";
			httpReq += "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n";
			httpReq += "Content-Type: application/json\r\n";
			httpReq += "Accept: application/json, text/event-stream\r\n";
			if (!authToken.isEmpty())
				httpReq += "Authorization: Bearer " + authToken + "\r\n";
			httpReq += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
			httpReq += "Connection: close\r\n\r\n";

			QElapsedTimer timer;
			timer.start();
			if (sock.write(httpReq) != httpReq.size() || sock.write(body) != body.size())
			{
				bridgeError("Failed to write MCP request");
				continue;
			}
			while (sock.bytesToWrite() > 0)
			{
				qint64 remaining = RequestTimeout - timer.elapsed();
				if (remaining <= 0 || !sock.waitForBytesWritten(int(remaining)))
					break;
			}
			if (sock.bytesToWrite() > 0)
			{
				bridgeError("Failed to send MCP request");
				continue;
			}

			timer.restart();
			QByteArray rawResp;
			McpHttp::Response response;
			int parsed = 0;
			while (timer.elapsed() < BridgeTimeout)
			{
				rawResp.append(sock.readAll());
				parsed = McpHttp::ParseResponse(
					std::string_view(rawResp.constData(), size_t(rawResp.size())), response);
				if (parsed || sock.state() == QAbstractSocket::UnconnectedState)
					break;
				qint64 remaining = BridgeTimeout - timer.elapsed();
				if (remaining <= 0 || (!sock.waitForReadyRead(int(remaining)) && !sock.bytesAvailable()))
					break;
			}

			if (parsed != 200)
			{
				bridgeError("Incomplete or invalid HTTP response from MCP server");
				continue;
			}
			if (response.status == 202 && !response.bodyLength)
			{
				bridgeError("MCP server did not return a response to the request");
				continue;
			}
			if (response.status != 200)
			{
				bridgeError(response.status == 401 ? QString("MCP authentication failed; check MINEIMATOR_MCP_TOKEN") :
					QString("MCP server returned HTTP %1").arg(response.status));
				continue;
			}
			QJsonDocument reply = QJsonDocument::fromJson(rawResp.mid(int(response.bodyOffset), int(response.bodyLength)));
			if (onlyNotifications)
				continue;

			QJsonArray expectedIds;
			bool expectBatch = req.isArray() && !req.array().isEmpty() &&
				req.array().size() <= MaxBatchSize && !BatchDuplicateIds(req.array());
			auto appendExpectedId = [&](const QJsonValue& value) {
				if (!notification(value))
				{
					QJsonObject obj = value.toObject();
					expectedIds.append(ValidEnvelope(obj) ? obj.value("id") : QJsonValue(QJsonValue::Null));
				}
			};
			if (expectBatch)
			{
				for (const QJsonValue& value : req.array())
					appendExpectedId(value);
			}
			else if (req.isObject())
				appendExpectedId(req.object());
			else
				expectedIds.append(QJsonValue(QJsonValue::Null));

			auto takeReply = [&](const QJsonValue& value) {
				if (!validReply(value))
					return false;
				QJsonValue id = value.toObject().value("id");
				for (int i = 0; i < expectedIds.size(); ++i)
				{
					if (expectedIds.at(i) == id)
					{
						expectedIds.removeAt(i);
						return true;
					}
				}
				return false;
			};
			bool valid = false;
			if (!expectBatch && reply.isObject())
				valid = takeReply(reply.object());
			else if (expectBatch && reply.isArray() && !reply.array().isEmpty())
			{
				valid = true;
				for (const QJsonValue& value : reply.array())
					valid = valid && takeReply(value);
			}
			if (!valid || !expectedIds.isEmpty())
			{
				bridgeError("Invalid JSON-RPC response from MCP server");
				continue;
			}
			write(reply.toJson(QJsonDocument::Compact));
		}
		return 0;
	}
}
