#include "McpServer.hpp"

#include "AppHandler.hpp"
#include "AppWindow.hpp"
#include "Diagnostics.hpp"
#include "Asset/DataStructure.hpp"
#include "Generated/Scripts.hpp"

#include <QBuffer>
#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QImage>
#include <QJsonDocument>
#include <QPixmap>

#include <iostream>
#include <string>

namespace CppProject
{
	namespace
	{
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

		QJsonObject MakeProp(const QString& type, const QString& desc)
		{
			QJsonObject o;
			o["type"] = type;
			o["description"] = desc;
			return o;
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

			if (!sid.isEmpty())
			{
				VarType found = save_id_find(StringType(sid));
				if (found != null_)
					if (obj_timeline* tl = ObjTypeOpt(obj_timeline, found.ToInt()))
						return tl;
			}
			if (args.contains("id") && args["id"].isDouble())
			{
				if (obj_timeline* tl = ObjTypeOpt(obj_timeline, IntType(args["id"].toDouble())))
					return tl;
			}
			if (args.contains(keyName) && args[keyName].isString())
			{
				QString target = args[keyName].toString();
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
							return tl;
					}
				}
			}
			return nullptr;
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

		QJsonObject SerializeTimelineSummary(obj_timeline* tl)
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

		VarType JsonToGmlVar(IntType vid, const QJsonValue& jv)
		{
			if (jv.isBool())
				return BoolType(jv.toBool());
			if (jv.isDouble())
				return RealType(jv.toDouble());
			if (jv.isString())
			{
				QString s = jv.toString();
				if (s.startsWith("#") && s.size() == 7)
					return ParseColorValue(jv);
				// Check if referencing a timeline save_id for target fields
				VarType ref = save_id_find(StringType(s));
				if (ref != null_)
					return ref;
				return StringType(s);
			}
			(void)vid;
			return null_;
		}
	}

	McpServer::~McpServer()
	{
		Stop();
	}

	bool McpServer::Start(quint16 port)
	{
		Stop();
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
		Diagnostics::LogInfo(QString("MCP server listening on http://127.0.0.1:%1/mcp").arg(listenPort));
		return true;
	}

	void McpServer::Stop()
	{
		for (auto it = buffers.begin(); it != buffers.end(); ++it)
		{
			if (QTcpSocket* s = it.key())
				s->disconnectFromHost();
		}
		buffers.clear();
		if (server)
		{
			server->close();
			delete server;
			server = nullptr;
		}
	}

	void McpServer::OnNewConnection()
	{
		while (server && server->hasPendingConnections())
		{
			QTcpSocket* socket = server->nextPendingConnection();
			if (!socket)
				continue;
			buffers.insert(socket, QByteArray());
			QObject::connect(socket, &QTcpSocket::readyRead, [this, socket]() { OnSocketReadyRead(socket); });
			QObject::connect(socket, &QTcpSocket::disconnected, [this, socket]() {
				buffers.remove(socket);
				socket->deleteLater();
			});
		}
	}

	void McpServer::OnSocketReadyRead(QTcpSocket* socket)
	{
		if (!buffers.contains(socket))
			return;
		QByteArray& buf = buffers[socket];
		buf.append(socket->readAll());

		int headerEnd = buf.indexOf("\r\n\r\n");
		if (headerEnd < 0)
			return;

		QByteArray headerBlock = buf.left(headerEnd);
		QList<QByteArray> lines = headerBlock.split('\n');
		if (lines.isEmpty())
			return;

		QList<QByteArray> reqLine = lines[0].trimmed().split(' ');
		if (reqLine.size() < 2)
			return;
		QByteArray method = reqLine[0].toUpper();
		QByteArray path = reqLine[1];

		int contentLength = 0;
		for (int i = 1; i < lines.size(); i++)
		{
			QByteArray line = lines[i].trimmed();
			int colon = line.indexOf(':');
			if (colon > 0 && line.left(colon).trimmed().toLower() == "content-length")
				contentLength = line.mid(colon + 1).trimmed().toInt();
		}

		int bodyStart = headerEnd + 4;
		if (buf.size() < bodyStart + contentLength)
			return;

		QByteArray body = buf.mid(bodyStart, contentLength);
		buf.remove(0, bodyStart + contentLength);

		HandleHttpRequest(socket, method, path, body);
	}

	void McpServer::SendHttpResponse(QTcpSocket* socket, int statusCode, const QByteArray& statusText, const QByteArray& contentType, const QByteArray& body)
	{
		QByteArray resp;
		resp += "HTTP/1.1 " + QByteArray::number(statusCode) + " " + statusText + "\r\n";
		resp += "Content-Type: " + contentType + "\r\n";
		resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
		resp += "Access-Control-Allow-Origin: *\r\n";
		resp += "Access-Control-Allow-Headers: Content-Type, Accept, Mcp-Session-Id\r\n";
		resp += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
		resp += "Connection: close\r\n\r\n";
		resp += body;
		socket->write(resp);
		socket->flush();
		socket->disconnectFromHost();
	}

	void McpServer::HandleHttpRequest(QTcpSocket* socket, const QByteArray& method, const QByteArray& path, const QByteArray& body)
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
			SendHttpResponse(socket, 200, "OK", "application/json", QJsonDocument(health).toJson(QJsonDocument::Compact));
			return;
		}
		if (method != "POST" || (path != "/mcp" && path != "/"))
		{
			SendHttpResponse(socket, 404, "Not Found", "application/json", "{\"error\":\"not found\"}");
			return;
		}

		QJsonParseError err;
		QJsonDocument doc = QJsonDocument::fromJson(body, &err);
		if (err.error != QJsonParseError::NoError || !doc.isObject())
		{
			QJsonObject rpcErr;
			rpcErr["jsonrpc"] = "2.0";
			rpcErr["id"] = QJsonValue::Null;
			QJsonObject e;
			e["code"] = -32700;
			e["message"] = "Parse error: " + err.errorString();
			rpcErr["error"] = e;
			SendHttpResponse(socket, 200, "OK", "application/json", QJsonDocument(rpcErr).toJson(QJsonDocument::Compact));
			return;
		}

		bool isNotification = false;
		QJsonObject reply = DispatchJsonRpc(doc.object(), isNotification);
		if (isNotification)
		{
			SendHttpResponse(socket, 202, "Accepted", "application/json", QByteArray());
			return;
		}
		SendHttpResponse(socket, 200, "OK", "application/json", QJsonDocument(reply).toJson(QJsonDocument::Compact));
	}

	QJsonObject McpServer::DispatchJsonRpc(const QJsonObject& req, bool& isNotification)
	{
		QString method = req["method"].toString();
		QJsonValue id = req.contains("id") ? req["id"] : QJsonValue::Undefined;
		QJsonObject params = req["params"].toObject();
		isNotification = id.isUndefined();

		if (method == "notifications/initialized" || method == "notifications/cancelled")
		{
			isNotification = true;
			return QJsonObject();
		}

		QJsonObject resp;
		resp["jsonrpc"] = "2.0";
		resp["id"] = id.isUndefined() ? QJsonValue::Null : id;

		try
		{
			if (method == "initialize")
				resp["result"] = HandleInitialize(params);
			else if (method == "ping")
				resp["result"] = QJsonObject();
			else if (method == "tools/list")
				resp["result"] = HandleToolsList();
			else if (method == "tools/call")
				resp["result"] = HandleToolsCall(params);
			else if (method == "resources/list")
				resp["result"] = HandleResourcesList();
			else if (method == "resources/read")
				resp["result"] = HandleResourcesRead(params);
			else
			{
				QJsonObject e;
				e["code"] = -32601;
				e["message"] = "Method not found: " + method;
				resp["error"] = e;
			}
		}
		catch (const QString& ex)
		{
			QJsonObject e;
			e["code"] = -32000;
			e["message"] = ex;
			resp["error"] = e;
		}
		catch (const std::exception& ex)
		{
			QJsonObject e;
			e["code"] = -32000;
			e["message"] = QString::fromUtf8(ex.what());
			resp["error"] = e;
		}
		catch (...)
		{
			QJsonObject e;
			e["code"] = -32000;
			e["message"] = "Unknown C++ exception during MCP call";
			resp["error"] = e;
		}
		return resp;
	}

	QJsonObject McpServer::HandleInitialize(const QJsonObject& params)
	{
		QString clientProto = params["protocolVersion"].toString("2025-03-26");
		QJsonObject caps;
		caps["tools"] = QJsonObject();
		caps["resources"] = QJsonObject();
		QJsonObject info;
		info["name"] = "mineimator";
		info["version"] = "1.3.9";
		QJsonObject res;
		res["protocolVersion"] = clientProto.isEmpty() ? "2025-03-26" : clientProto;
		res["capabilities"] = caps;
		res["serverInfo"] = info;
		return res;
	}

	QJsonObject McpServer::HandleToolsList()
	{
		QJsonArray tools;
		tools.append(MakeToolDef("get_app_state", "Get live Mine-imator project, playback, renderer, and selection state.", QJsonObject()));
		tools.append(MakeToolDef("list_timelines", "List all timelines in the current scene graph with IDs, hierarchy, transforms, and flags.", QJsonObject()));

		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id (preferred)");
			p["name"] = MakeProp("string", "Timeline display name");
			tools.append(MakeToolDef("get_timeline", "Inspect a timeline's properties, transforms, and keyframes.", p));
		}
		{
			QJsonObject p;
			p["type"] = MakeProp("string", "Object type: character, camera, cube, sphere, cylinder, cone, surface, point_light, spot_light, text, item, block, particle_spawner, folder, audio_track, path");
			p["name"] = MakeProp("string", "Optional custom display name");
			p["parent_save_id"] = MakeProp("string", "Optional parent timeline save_id");
			p["values"] = MakeProp("object", "Optional map of e_value names to initial values (e.g. POS_X, POS_Y, POS_Z, ROT_Z, SCA_X, LIGHT_COLOR)");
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
			p["save_ids"] = MakeProp("array", "List of save_ids to select (empty deselects all)");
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
			p["save_id"] = MakeProp("string", "Child timeline save_id");
			p["parent_save_id"] = MakeProp("string", "New parent timeline save_id, or 'root'");
			tools.append(MakeToolDef("set_timeline_parent", "Reparent a timeline in the scene hierarchy.", p, {"save_id", "parent_save_id"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["hide"] = MakeProp("boolean", "Hide timeline");
			p["lock"] = MakeProp("boolean", "Lock timeline");
			p["ghost"] = MakeProp("boolean", "Ghost mode");
			tools.append(MakeToolDef("set_timeline_flags", "Toggle hide, lock, or ghost flags on a timeline.", p));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("number", "Optional frame number (defaults to current marker; creates/updates keyframe at this frame)");
			p["values"] = MakeProp("object", "Map of e_value names (e.g. POS_X, ROT_Y, SCA_Z, ALPHA, RGB_MUL '#RRGGBB', CAM_FOV, LIGHT_STRENGTH, TEXT, TRANSITION) to values");
			tools.append(MakeToolDef("set_timeline_values", "Set one or more keyframeable properties on a timeline at any frame.", p, {"values"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("number", "Frame position");
			p["values"] = MakeProp("object", "Optional map of e_value names to values");
			tools.append(MakeToolDef("add_keyframe", "Add or update a keyframe on a timeline at the given frame.", p, {"frame"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Timeline save_id");
			p["name"] = MakeProp("string", "Timeline display name");
			p["frame"] = MakeProp("number", "Frame position of keyframe to delete");
			tools.append(MakeToolDef("delete_keyframe", "Delete a keyframe on a timeline at the given frame.", p, {"frame"}));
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
			tools.append(MakeToolDef("add_camera_effect", "Attach a camera post-processing effect to a camera timeline.", p, {"effect"}));
		}
		{
			QJsonObject p;
			p["save_id"] = MakeProp("string", "Target timeline save_id");
			p["name"] = MakeProp("string", "Target timeline display name");
			p["modifier"] = MakeProp("string", "Modifier name: audio_reactive, shake, frameskip, look_at, ik, bend_ik, copy_pos, copy_rot, copy_scale, copy_bend, limit_pos, limit_rot, limit_scale, limit_bend, path, fog_noise, fog_color_ramp, fog_emissive, fog_wind, fog_density_path, fog_voxel, fog_top_cutoff");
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
			p["samples"] = MakeProp("number", "Render samples");
			p["shadows"] = MakeProp("boolean", "Enable shadows");
			p["planar_mirrors"] = MakeProp("boolean", "Enable planar mirrors globally");
			p["smoke_simulation"] = MakeProp("boolean", "Enable 3D smoke simulation globally");
			p["preset"] = MakeProp("string", "Optional .mirender preset filename to load (e.g. 'Balanced (Medium).mirender')");
			tools.append(MakeToolDef("set_render_settings", "Configure project render settings or load a render preset.", p));
		}
		{
			QJsonObject p;
			p["action"] = MakeProp("string", "Action: new, save, open, list_presets");
			p["path"] = MakeProp("string", "File path for open/save");
			tools.append(MakeToolDef("project_action", "Create, open, or save a .miproject or list available render presets.", p, {"action"}));
		}
		{
			QJsonObject p;
			p["save_path"] = MakeProp("string", "Optional PNG file path to also save screenshot on disk");
			tools.append(MakeToolDef("capture_viewport", "Capture the live Mine-imator viewport/window as a PNG image for visual inspection.", p));
		}
		{
			QJsonObject p;
			p["output_path"] = MakeProp("string", "Destination video file path (e.g. 'C:/path/to/video.mp4')");
			p["width"] = MakeProp("integer", "Video width in pixels (default 1280)");
			p["height"] = MakeProp("integer", "Video height in pixels (default 720)");
			p["fps"] = MakeProp("number", "Framerate (default 30)");
			p["renderer"] = MakeProp("string", "Renderer mode: realistic, standard, or quick (default realistic)");
			p["bitrate"] = MakeProp("integer", "Video bitrate in bps (default 4000000)");
			p["start_frame"] = MakeProp("number", "Optional start frame (default 0)");
			p["end_frame"] = MakeProp("number", "Optional end frame (default timeline_length)");
			p["watermark"] = MakeProp("boolean", "Include watermark (default false)");
			p["include_audio"] = MakeProp("boolean", "Include audio tracks (default false)");
			p["camera_save_id"] = MakeProp("string", "Optional camera save_id to render from");
			tools.append(MakeToolDef("export_video", "Render and export the animation to an MP4/MOV/WMV video file asynchronously. Poll get_app_state until window_state is empty.", p, {"output_path"}));
		}
		tools.append(MakeToolDef("list_enums", "List all valid e_value, e_tl_type, e_cam_fx, and e_modifier names.", QJsonObject()));

		QJsonObject res;
		res["tools"] = tools;
		return res;
	}

	QJsonObject McpServer::HandleToolsCall(const QJsonObject& params)
	{
		if (!global::_app)
			return MakeTextResult("Mine-imator app is still starting up.", true);

		QString name = params["name"].toString();
		QJsonObject args = params["arguments"].toObject();

		if (name == "get_app_state") return ToolGetAppState();
		if (name == "list_timelines") return ToolListTimelines();
		if (name == "get_timeline") return ToolGetTimeline(args);
		if (name == "create_object") return ToolCreateObject(args);
		if (name == "delete_timeline") return ToolDeleteTimeline(args);
		if (name == "duplicate_timeline") return ToolDuplicateTimeline(args);
		if (name == "select_timelines") return ToolSelectTimelines(args);
		if (name == "rename_timeline") return ToolRenameTimeline(args);
		if (name == "set_timeline_parent") return ToolSetTimelineParent(args);
		if (name == "set_timeline_flags") return ToolSetTimelineFlags(args);
		if (name == "set_timeline_values") return ToolSetTimelineValues(args);
		if (name == "add_keyframe") return ToolAddKeyframe(args);
		if (name == "delete_keyframe") return ToolDeleteKeyframe(args);
		if (name == "set_playback") return ToolSetPlayback(args);
		if (name == "add_camera_effect") return ToolAddCameraEffect(args);
		if (name == "add_modifier") return ToolAddModifier(args);
		if (name == "set_planar_mirror") return ToolSetPlanarMirror(args);
		if (name == "configure_smoke_simulation") return ToolConfigureSmokeSimulation(args);
		if (name == "set_render_settings") return ToolSetRenderSettings(args);
		if (name == "project_action") return ToolProjectAction(args);
		if (name == "capture_viewport") return ToolCaptureViewport(args);
		if (name == "export_video") return ToolExportVideo(args);
		if (name == "list_enums") return ToolListEnums();

		return MakeTextResult("Unknown tool: " + name, true);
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
		addRes("mineimator://scene", "Scene Graph", "Live hierarchy of all timelines in the current project");
		addRes("mineimator://enums", "Valid Enums", "All valid e_value, e_tl_type, e_cam_fx, and e_modifier names");
		QJsonObject res;
		res["resources"] = resources;
		return res;
	}

	QJsonObject McpServer::HandleResourcesRead(const QJsonObject& params)
	{
		QString uri = params["uri"].toString();
		QJsonObject toolRes;
		if (uri == "mineimator://state")
			toolRes = ToolGetAppState();
		else if (uri == "mineimator://scene")
			toolRes = ToolListTimelines();
		else if (uri == "mineimator://enums")
			toolRes = ToolListEnums();
		else
			throw QString("Unknown resource URI: " + uri);

		QString text = toolRes["content"].toArray()[0].toObject()["text"].toString();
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
		o["project_name"] = global::_app->project_name.ToStr().QStr();
		o["project_folder"] = global::_app->project_folder.QStr();
		o["timeline_marker"] = global::_app->timeline_marker.ToReal();
		o["timeline_length"] = global::_app->timeline_length.ToReal();
		o["project_tempo"] = global::_app->project_tempo.ToReal();
		o["timeline_playing"] = bool(global::_app->timeline_playing);
		o["project_render_samples"] = global::_app->project_render_samples.ToReal();
		o["project_render_shadows"] = bool(global::_app->project_render_shadows);
		o["project_render_planar_mirrors"] = bool(global::_app->project_render_planar_mirrors);
		o["project_render_smoke_simulation"] = bool(global::_app->project_render_smoke_simulation);
		o["window_state"] = global::_app->window_state.QStr();
		if (global::_app->window_state.QStr() == "export_movie")
		{
			o["export_filename"] = global::_app->export_filename.QStr();
			o["export_frame"] = global::_app->exportmovie_frame;
			double durSec = (global::_app->exportmovie_marker_end.ToReal() - global::_app->exportmovie_marker_start.ToReal()) / std::max(1.0, global::_app->project_tempo.ToReal());
			o["export_total_frames"] = std::ceil(durSec * global::_app->exportmovie_framespersecond.ToReal());
		}
		if (List* tls = FindList(global::_app->project_timeline_list))
			o["timeline_count"] = qint64(tls->vec.size());
		return MakeJsonResult(o);
	}

	QJsonObject McpServer::ToolListTimelines()
	{
		QJsonArray arr;
		if (List* tls = FindList(global::_app->project_timeline_list))
		{
			for (IntType i = 0; i < tls->vec.size(); i++)
			{
				if (obj_timeline* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt()))
					arr.append(SerializeTimelineSummary(tl));
			}
		}
		QJsonObject out;
		out["count"] = arr.size();
		out["timelines"] = arr;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolGetTimeline(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		QJsonObject o = SerializeTimelineSummary(tl);
		QJsonObject vals;
		if (List* vnames = FindList(global::value_name_list))
		{
			for (IntType v = 0; v < vnames->vec.size() && v < tl->value.Arr().Size(); v++)
			{
				VarType cur = tl->value[v];
				VarType def = (v < tl->value_default.Size()) ? tl->value_default[v] : VarType();
				if (cur != def && cur != null_)
				{
					QString k = vnames->vec[v].value.ToStr().QStr();
					if (cur.IsString())
						vals[k] = cur.ToStr().QStr();
					else if (cur.IsBool())
						vals[k] = bool(cur);
					else if (cur.IsReal() || cur.IsInt())
						vals[k] = cur.ToReal();
				}
			}
		}
		o["values"] = vals;

		QJsonArray kfsArr;
		if (List* kfs = FindList(tl->keyframe_list))
		{
			for (IntType i = 0; i < kfs->vec.size(); i++)
			{
				if (obj_keyframe* kf = ObjTypeOpt(obj_keyframe, kfs->vec[i].value.ToInt()))
				{
					QJsonObject ko;
					ko["id"] = qint64(kf->id);
					ko["frame"] = kf->position.ToReal();
					ko["selected"] = bool(kf->selected);
					kfsArr.append(ko);
				}
			}
		}
		o["keyframes"] = kfsArr;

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
		return MakeJsonResult(o);
	}

	QJsonObject McpServer::ToolCreateObject(const QJsonObject& args)
	{
		QString typeStr = args["type"].toString().trimmed().toLower();
		obj_bench_settings* bench = ObjTypeOpt(obj_bench_settings, global::_app->bench_settings);
		if (!bench)
			return MakeTextResult("Bench settings not initialized.", true);

		obj_timeline* created = nullptr;
		if (typeStr == "folder")
		{
			IntType tlId = new_tl(e_tl_type_FOLDER);
			created = ObjTypeOpt(obj_timeline, tlId);
			if (created)
			{
				tl_deselect_all();
				tl_select(ScopeAny(created->id));
				app_update_tl_edit(ScopeAny(global::_app->id));
			}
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

			IntType prevCount = 0;
			if (List* tlList = FindList(global::_app->project_timeline_list))
				prevCount = tlList->vec.size();

			VarType oldTab = global::_app->bench_tab;
			VarType oldPlaceNew = global::_app->setting_place_new;
			global::_app->bench_tab = benchTab;
			global::_app->setting_place_new = false;
			action_bench_create(ScopeAny(global::_app->id), e_bench_button_CREATE);
			global::_app->setting_place_new = oldPlaceNew;
			global::_app->bench_tab = oldTab;

			if (List* tlList = FindList(global::_app->project_timeline_list))
			{
				if (tlList->vec.size() > prevCount)
					created = ObjTypeOpt(obj_timeline, tlList->vec[prevCount].value.ToInt());
			}
			if (!created)
				created = ObjTypeOpt(obj_timeline, global::tl_edit.ToInt());
		}

		if (!created)
			return MakeTextResult("Failed to create object of type: " + typeStr, true);

		if (args.contains("name") && args["name"].isString())
		{
			created->name = StringType(args["name"].toString());
			tl_update_display_name(ScopeAny(created->id));
		}
		if (args.contains("parent_save_id") && args["parent_save_id"].isString())
		{
			VarType pref = save_id_find(StringType(args["parent_save_id"].toString()));
			if (pref != null_)
				tl_set_parent(ScopeAny(created->id), pref);
		}
		if (args.contains("values") && args["values"].isObject())
		{
			QJsonObject vargs;
			vargs["save_id"] = created->save_id.ToStr().QStr();
			vargs["values"] = args["values"].toObject();
			ToolSetTimelineValues(vargs);
		}
		tl_update_list(ScopeAny(global::_app->id));
		tl_update_matrix(ScopeAny(created->id));
		project_update_counts();

		return MakeJsonResult(SerializeTimelineSummary(created));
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
		action_tl_remove(ScopeAny(global::_app->id));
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
		tl_deselect_all();
		int selectedCount = 0;
		if (args.contains("save_ids") && args["save_ids"].isArray())
		{
			for (const QJsonValue& v : args["save_ids"].toArray())
			{
				VarType found = save_id_find(StringType(v.toString()));
				if (found != null_)
				{
					if (obj_timeline* tl = ObjTypeOpt(obj_timeline, found.ToInt()))
					{
						tl_select(ScopeAny(tl->id));
						selectedCount++;
					}
				}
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
		QString newName = args.contains("new_name") ? args["new_name"].toString() : args["name"].toString();
		tl->name = StringType(newName);
		tl_update_display_name(ScopeAny(tl->id));
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolSetTimelineParent(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		QString psid = args["parent_save_id"].toString();
		VarType newParent = (psid == "root" || psid.isEmpty()) ? VarType(global::_app->id) : save_id_find(StringType(psid));
		if (newParent == null_)
			return MakeTextResult("Parent timeline not found: " + psid, true);
		tl_set_parent(ScopeAny(tl->id), newParent);
		tl_update_list(ScopeAny(global::_app->id));
		tl_update_matrix(ScopeAny(tl->id));
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolSetTimelineFlags(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		if (args.contains("hide")) tl->hide = BoolType(args["hide"].toBool());
		if (args.contains("lock")) tl->lock = BoolType(args["lock"].toBool());
		if (args.contains("ghost")) tl->ghost = BoolType(args["ghost"].toBool());
		return MakeJsonResult(SerializeTimelineSummary(tl));
	}

	QJsonObject McpServer::ToolSetTimelineValues(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);

		if (args.contains("frame") && args["frame"].isDouble())
			global::_app->timeline_marker = RealType(args["frame"].toDouble());

		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));

		QJsonObject valuesObj = args["values"].toObject();
		QJsonArray applied;
		QJsonArray unknown;

		tl_value_set_start(ScopeAny(global::_app->id), null_, false);
		for (auto it = valuesObj.begin(); it != valuesObj.end(); ++it)
		{
			IntType vid = FindListIndexCI(global::value_name_list, it.key());
			if (vid < 0)
			{
				unknown.append(it.key());
				continue;
			}
			VarType gval = JsonToGmlVar(vid, it.value());
			tl_value_set(ScopeAny(global::_app->id), vid, gval, false);
			applied.append(it.key());
		}
		tl_value_set_done();
		tl_update_matrix(ScopeAny(tl->id));
		tl_update_length();

		QJsonObject out;
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["frame"] = global::_app->timeline_marker.ToReal();
		out["applied"] = applied;
		if (!unknown.isEmpty())
			out["unknown"] = unknown;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolAddKeyframe(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		RealType frame = args["frame"].toDouble(global::_app->timeline_marker.ToReal());
		IntType kfId = tl_keyframe_add(ScopeAny(tl->id), frame);
		tl_update_length();

		if (args.contains("values") && args["values"].isObject())
		{
			QJsonObject vargs = args;
			vargs["frame"] = frame;
			ToolSetTimelineValues(vargs);
		}
		QJsonObject out;
		out["keyframe_id"] = qint64(kfId);
		out["frame"] = frame;
		out["save_id"] = tl->save_id.ToStr().QStr();
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolDeleteKeyframe(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		RealType frame = args["frame"].toDouble();
		int removed = 0;
		if (List* kfs = FindList(tl->keyframe_list))
		{
			for (IntType i = kfs->vec.size() - 1; i >= 0; i--)
			{
				if (obj_keyframe* kf = ObjTypeOpt(obj_keyframe, kfs->vec[i].value.ToInt()))
				{
					if (std::abs(kf->position.ToReal() - frame) < 0.001)
					{
						kfs->vec.removeAt(i);
						instance_destroy(ScopeAny(kf->id));
						removed++;
					}
				}
			}
		}
		tl_update_length();
		QJsonObject out;
		out["removed"] = removed;
		out["frame"] = frame;
		return MakeJsonResult(out);
	}

	QJsonObject McpServer::ToolSetPlayback(const QJsonObject& args)
	{
		if (args.contains("marker") && args["marker"].isDouble())
			global::_app->timeline_marker = RealType(args["marker"].toDouble());
		if (args.contains("tempo") && args["tempo"].isDouble())
			global::_app->project_tempo = std::max(1.0, args["tempo"].toDouble());
		if (args.contains("playing") && args["playing"].isBool())
		{
			bool wantPlay = args["playing"].toBool();
			if (wantPlay != bool(global::_app->timeline_playing))
				action_tl_play(ScopeAny(global::_app->id), !wantPlay);
		}
		if (args.contains("repeat") && args["repeat"].isString())
		{
			QString r = args["repeat"].toString().toLower();
			if (r == "off") { global::_app->timeline_repeat = false; global::_app->timeline_seamless_repeat = false; }
			else if (r == "repeat") { global::_app->timeline_repeat = true; global::_app->timeline_seamless_repeat = false; }
			else if (r == "seamless") { global::_app->timeline_repeat = true; global::_app->timeline_seamless_repeat = true; }
		}
		return ToolGetAppState();
	}

	QJsonObject McpServer::ToolAddCameraEffect(const QJsonObject& args)
	{
		obj_timeline* cam = FindTimelineByArg(args, "camera_save_id", "camera_name");
		if (!cam)
		{
			// Fallback to first camera in scene
			if (List* tls = FindList(global::_app->project_timeline_list))
			{
				for (IntType i = 0; i < tls->vec.size(); i++)
				{
					obj_timeline* tl = ObjTypeOpt(obj_timeline, tls->vec[i].value.ToInt());
					if (tl && tl->type == e_tl_type_CAMERA) { cam = tl; break; }
				}
			}
		}
		if (!cam || cam->type != e_tl_type_CAMERA)
			return MakeTextResult("Camera timeline not found.", true);

		QString fxName = args["effect"].toString().trimmed().toLower();
		IntType fxType = FindListIndexCI(global::camera_effect_name_list, fxName);
		if (fxType < 0)
			return MakeTextResult("Unknown camera effect: " + fxName, true);

		tl_deselect_all();
		tl_select(ScopeAny(cam->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		BoolType ok = action_tl_camera_effect_add(ScopeAny(global::_app->id), fxType);
		QJsonObject out;
		out["ok"] = bool(ok);
		out["camera_save_id"] = cam->save_id.ToStr().QStr();
		out["effect"] = fxName;
		return MakeJsonResult(out, !ok);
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

		tl_deselect_all();
		tl_select(ScopeAny(tl->id));
		app_update_tl_edit(ScopeAny(global::_app->id));
		BoolType ok = action_tl_modifier_add(ScopeAny(global::_app->id), modType);
		QJsonObject out;
		out["ok"] = bool(ok);
		out["save_id"] = tl->save_id.ToStr().QStr();
		out["modifier"] = modName;
		return MakeJsonResult(out, !ok);
	}

	QJsonObject McpServer::ToolSetPlanarMirror(const QJsonObject& args)
	{
		obj_timeline* tl = FindTimelineByArg(args);
		if (!tl)
			return MakeTextResult("Timeline not found.", true);
		if (args.contains("enabled")) tl->planar_mirror = BoolType(args["enabled"].toBool());
		if (args.contains("mix")) tl->planar_mirror_mix = std::clamp(args["mix"].toDouble(), 0.0, 1.0);
		if (args.contains("roughness")) tl->planar_mirror_roughness = std::clamp(args["roughness"].toDouble(), 0.0, 1.0);
		if (args.contains("tint")) tl->planar_mirror_tint = ParseColorValue(args["tint"], tl->planar_mirror_tint.ToInt());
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

		return ToolGetTimeline(args);
	}

	QJsonObject McpServer::ToolSetRenderSettings(const QJsonObject& args)
	{
		if (args.contains("samples")) global::_app->project_render_samples = std::max(1.0, args["samples"].toDouble());
		if (args.contains("shadows")) global::_app->project_render_shadows = BoolType(args["shadows"].toBool());
		if (args.contains("planar_mirrors")) global::_app->project_render_planar_mirrors = BoolType(args["planar_mirrors"].toBool());
		if (args.contains("smoke_simulation")) global::_app->project_render_smoke_simulation = BoolType(args["smoke_simulation"].toBool());
		if (args.contains("preset") && args["preset"].isString())
		{
			QString presetPath = QDir(QString(gmlGlobal::working_directory.QStr()) + "/Data/Render").filePath(args["preset"].toString());
			if (QFileInfo::exists(presetPath))
				action_project_render_preset(ScopeAny(global::_app->id), StringType(presetPath));
			else
				return MakeTextResult("Render preset not found: " + presetPath, true);
		}
		return ToolGetAppState();
	}

	QJsonObject McpServer::ToolProjectAction(const QJsonObject& args)
	{
		QString act = args["action"].toString().toLower();
		if (act == "new")
		{
			popup_close(ScopeAny(global::_app->id));
			project_reset(ScopeAny(global::_app->id));
			if (args.contains("name") && args["name"].isString())
				global::_app->project_name = StringType(args["name"].toString());
			if (args.contains("folder") && args["folder"].isString())
			{
				QString folder = args["folder"].toString();
				QDir().mkpath(folder);
				global::_app->project_folder = StringType(folder);
				QString pname = global::_app->project_name.ToStr().QStr();
				if (pname.isEmpty()) pname = "New Project";
				global::_app->project_file = StringType(QDir(folder).filePath(pname + ".miproject"));
			}
			return ToolGetAppState();
		}
		if (act == "save")
		{
			QString path = args["path"].toString();
			project_save(ScopeAny(global::_app->id), StringType(path));
			QJsonObject out;
			out["saved"] = true;
			out["path"] = path.isEmpty() ? global::_app->project_folder.QStr() : path;
			return MakeJsonResult(out);
		}
		if (act == "open")
		{
			QString path = args["path"].toString();
			if (path.isEmpty() || !QFileInfo::exists(path))
				return MakeTextResult("Project file does not exist: " + path, true);
			BoolType ok = project_load(ScopeAny(global::_app->id), StringType(path));
			QJsonObject out;
			out["loaded"] = bool(ok);
			out["path"] = path;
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
		if (!savePath.isEmpty())
			img.save(savePath, "PNG");

		QByteArray pngBytes;
		QBuffer qbuf(&pngBytes);
		qbuf.open(QIODevice::WriteOnly);
		img.save(&qbuf, "PNG");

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

	QJsonObject McpServer::ToolExportVideo(const QJsonObject& args)
	{
		if (global::_app->window_state.QStr() == "export_movie" || global::_app->window_state.QStr() == "export_image")
			return MakeTextResult("An export is already in progress.", true);

		QString outPath = args["output_path"].toString().trimmed();
		if (outPath.isEmpty())
			return MakeTextResult("output_path is required.", true);

		QDir().mkpath(QFileInfo(outPath).absolutePath());
		QString ext = QFileInfo(outPath).suffix().toLower();
		if (ext.isEmpty()) { ext = "mp4"; outPath += ".mp4"; }

		IntType width = args.contains("width") ? IntType(args["width"].toInt()) : global::_app->project_video_width.ToInt();
		IntType height = args.contains("height") ? IntType(args["height"].toInt()) : global::_app->project_video_height.ToInt();
		if (width <= 0) width = 1280;
		if (height <= 0) height = 720;
		width = IntType(std::ceil(double(width) / 2.0) * 2.0);
		height = IntType(std::ceil(double(height) / 2.0) * 2.0);

		RealType fps = args.contains("fps") ? args["fps"].toDouble() : 30.0;
		if (fps <= 0) fps = 30.0;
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

		if (args.contains("camera_save_id") && args["camera_save_id"].isString())
		{
			if (obj_timeline* cam = FindTimelineByArg(args, "camera_save_id", "camera_name"))
				global::_app->timeline_camera = cam->id;
		}

		RealType startFrame = args.contains("start_frame") ? args["start_frame"].toDouble() : 0.0;
		RealType endFrame = args.contains("end_frame") ? args["end_frame"].toDouble() : global::_app->timeline_length.ToReal();
		if (endFrame <= startFrame)
			endFrame = startFrame + global::_app->project_tempo.ToReal() * 3.0;

		popup_close(ScopeAny(global::_app->id));

		global::_app->project_video_width = width;
		global::_app->project_video_height = height;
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

		QString fmt = (ext == "wmv") ? "asf" : ext;
		movie_set(RealType(width), RealType(height), bitrate, fps, includeAudio);
		VarType err = movie_start(StringType(outPath), StringType(fmt));
		if (err.ToInt() < 0)
			return MakeTextResult(QString("movie_start failed with error code %1").arg(err.ToInt()), true);

		global::render_background = true;
		global::render_hidden = false;
		global::render_watermark = watermark;
		global::_app->exportmovie_start = get_timer();
		global::_app->exportmovie_frame_last_time = global::_app->exportmovie_start;
		global::_app->exportmovie_frame = 0;
		export_start(ScopeAny(global::_app->id), StringType("export_movie"));
		global::_app->timeline_marker = startFrame;
		action_tl_play_start(ScopeAny(global::_app->id));
		app_update_animate(ScopeAny(global::_app->id));

		double durSec = (endFrame - startFrame) / std::max(1.0, global::_app->project_tempo.ToReal());
		QJsonObject out;
		out["started"] = true;
		out["output_path"] = outPath;
		out["width"] = qint64(width);
		out["height"] = qint64(height);
		out["fps"] = fps;
		out["start_frame"] = startFrame;
		out["end_frame"] = endFrame;
		out["total_frames"] = std::ceil(durSec * fps);
		return MakeJsonResult(out);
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
		out["e_value"] = listToArr(global::value_name_list);
		return MakeJsonResult(out);
	}

	// ---- Native --mcp-stdio Bridge ----

	int McpServer::RunStdioBridge(quint16 port)
	{
		std::string line;
		while (std::getline(std::cin, line))
		{
			if (line.empty())
				continue;

			QTcpSocket sock;
			sock.connectToHost(QHostAddress::LocalHost, port);
			if (!sock.waitForConnected(3000))
			{
				QJsonParseError perr;
				QJsonDocument reqDoc = QJsonDocument::fromJson(QByteArray::fromStdString(line), &perr);
				QJsonValue id = (perr.error == QJsonParseError::NoError && reqDoc.isObject() && reqDoc.object().contains("id"))
					? QJsonValue(reqDoc.object()["id"]) : QJsonValue(QJsonValue::Null);
				QJsonObject errObj;
				errObj["code"] = -32001;
				errObj["message"] = QString("Mine-imator MCP server is not running on 127.0.0.1:%1. Start Mine-imator first.").arg(port);
				QJsonObject resp;
				resp["jsonrpc"] = "2.0";
				resp["id"] = id;
				resp["error"] = errObj;
				std::cout << QJsonDocument(resp).toJson(QJsonDocument::Compact).toStdString() << "\n" << std::flush;
				continue;
			}

			QByteArray body = QByteArray::fromStdString(line);
			QByteArray httpReq;
			httpReq += "POST /mcp HTTP/1.1\r\n";
			httpReq += "Host: 127.0.0.1:" + QByteArray::number(port) + "\r\n";
			httpReq += "Content-Type: application/json\r\n";
			httpReq += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
			httpReq += "Connection: close\r\n\r\n";
			httpReq += body;

			sock.write(httpReq);
			sock.flush();

			QByteArray rawResp;
			while (sock.waitForReadyRead(30000))
				rawResp.append(sock.readAll());

			int headerEnd = rawResp.indexOf("\r\n\r\n");
			if (headerEnd >= 0)
			{
				QByteArray respBody = rawResp.mid(headerEnd + 4).trimmed();
				if (!respBody.isEmpty())
					std::cout << respBody.toStdString() << "\n" << std::flush;
			}
		}
		return 0;
	}
}
