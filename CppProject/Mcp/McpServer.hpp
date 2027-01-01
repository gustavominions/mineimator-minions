#pragma once

#include "Common.hpp"
#include "McpHttp.hpp"

#include <QTcpServer>
#include <QTcpSocket>
#include <QHash>
#include <QByteArray>
#include <QJsonObject>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <QLockFile>
#include <QElapsedTimer>
#include <QStringList>
#include <memory>

class QDialog;
class QWidget;

namespace CppProject
{
	class McpServer
	{
	public:
		static constexpr quint16 DefaultPort = 47321;

		McpServer() = default;
		~McpServer();

		bool Start(quint16 port = DefaultPort);
		void Stop();
		bool IsRunning() const { return server != nullptr && server->isListening(); }
		quint16 Port() const { return listenPort; }
		void PumpRenderQueue();
		bool RenderQueueBusy() const { return renderQueueRunning || renderQueueActive >= 0; }
		void InitializeRenderQueuePersistence();
		void ShowRenderQueue(QWidget* parent);

		// Standalone stdio <-> HTTP JSON-RPC bridge for CLI MCP clients (--mcp-stdio)
		static int RunStdioBridge(quint16 port = DefaultPort);

	private:
		void OnNewConnection();
		void OnSocketReadyRead(QTcpSocket* socket);
		void HandleHttpRequest(QPointer<QTcpSocket> socket, const QByteArray& method, const QByteArray& path, const QByteArray& body);
		void SendHttpResponse(QPointer<QTcpSocket> socket, int statusCode, const QByteArray& statusText, const QByteArray& contentType, const QByteArray& body);

		QJsonObject DispatchJsonRpc(const QJsonObject& req, bool& isNotification);
		QJsonObject HandleInitialize(const QJsonObject& params);
		QJsonObject HandleToolsList();
		QJsonObject HandleToolsCall(const QJsonObject& params);
		QJsonObject HandleResourcesList();
		QJsonObject HandleResourcesRead(const QJsonObject& params);

		// Tool executors
		QJsonObject ToolGetAppState();
		QJsonObject ToolCompositionGuide(const QJsonObject& args, bool apply);
		QJsonObject ToolGetEnvironment();
		QJsonObject ToolSetEnvironment(const QJsonObject& args);
		QJsonObject ToolListTimelines(const QJsonObject& args = {});
		QJsonObject ToolGetTimeline(const QJsonObject& args);
		QJsonObject ToolGetTimelines(const QJsonObject& args);
		QJsonObject ToolCreateObject(const QJsonObject& args);
		QJsonObject ToolDeleteTimeline(const QJsonObject& args);
		QJsonObject ToolDuplicateTimeline(const QJsonObject& args);
		QJsonObject ToolSelectTimelines(const QJsonObject& args);
		QJsonObject ToolRenameTimeline(const QJsonObject& args);
		QJsonObject ToolRenameTimelines(const QJsonObject& args);
		QJsonObject ToolSetTimelineParent(const QJsonObject& args);
		QJsonObject ToolSetTimelineFlags(const QJsonObject& args);
		QJsonObject ToolSetRendererVisibility(const QJsonObject& args);
		QJsonObject ToolSetLightShadows(const QJsonObject& args);
		QJsonObject ToolSetLightFalloff(const QJsonObject& args);
		QJsonObject ToolSetAreaLightShape(const QJsonObject& args);
		QJsonObject ToolConfigureLightBeam(const QJsonObject& args);
		QJsonObject ToolConfigureLightGobo(const QJsonObject& args);
		QJsonObject ToolSetRotationPivot(const QJsonObject& args);
		QJsonObject ToolSetTimelineValues(const QJsonObject& args);
		QJsonObject ToolSetLightTemperature(const QJsonObject& args);
		QJsonObject ToolSetLightOutputKeys(const QJsonObject& args);
		QJsonObject ToolCameraLookAt(const QJsonObject& args);
		QJsonObject ToolGetCameraFraming(const QJsonObject& args);
		QJsonObject ToolGetVideoTemplates(const QJsonObject& args);
		QJsonObject ToolSetVideoTemplate(const QJsonObject& args);
		QJsonObject ToolCameraExposure(const QJsonObject& args, bool apply);
		QJsonObject ToolConfigureCameraDof(const QJsonObject& args);
		QJsonObject ToolConfigureCameraBloom(const QJsonObject& args);
		QJsonObject ToolConfigureCameraGrade(const QJsonObject& args);
		QJsonObject ToolGetCameraLens(const QJsonObject& args);
		QJsonObject ToolSetCameraLens(const QJsonObject& args);
		QJsonObject ToolSetCameraLensKeys(const QJsonObject& args);
		QJsonObject ToolCameraCutSheet(const QJsonObject& args);
		QJsonObject ToolCameraCut(const QJsonObject& args, bool apply);
		QJsonObject ToolCameraFocusTarget(const QJsonObject& args, bool apply);
		QJsonObject ToolAddKeyframe(const QJsonObject& args);
		QJsonObject ToolSetKeyframes(const QJsonObject& args);
		QJsonObject ToolSetKeyframePositions(const QJsonObject& args);
		QJsonObject ToolSetKeyframeTransforms(const QJsonObject& args);
		QJsonObject ToolEditExistingTransformKeys(const QJsonObject& args, bool positionsOnly);
		QJsonObject ToolSetKeyframeCurve(const QJsonObject& args);
		QJsonObject ToolSetKeyframeChannelCurve(const QJsonObject& args);
		QJsonObject ToolSaveAnimationClip(const QJsonObject& args);
		QJsonObject ToolApplyAnimationClip(const QJsonObject& args);
		QJsonObject ToolDeleteKeyframe(const QJsonObject& args);
		QJsonObject ToolDeleteKeyframes(const QJsonObject& args);
		QJsonObject ToolAnimationLayers(const QString& name, const QJsonObject& args);
		QJsonObject ToolSetPlayback(const QJsonObject& args);
		QJsonObject ToolAddCameraEffect(const QJsonObject& args);
		QJsonObject ToolListCameraEffects(const QJsonObject& args);
		QJsonObject ToolAddModifier(const QJsonObject& args);
		QJsonObject ToolListModifiers(const QJsonObject& args);
		QJsonObject ToolConfigureIK(const QJsonObject& args);
		QJsonObject ToolConfigureLookAt(const QJsonObject& args);
		QJsonObject ToolCapturePose(const QJsonObject& args);
		QJsonObject ToolApplyPose(const QJsonObject& args);
		QJsonObject ToolMirrorPose(const QJsonObject& args);
		QJsonObject ToolPoseLibrary(const QJsonObject& args);
		QJsonObject ToolConfigureParticles(const QJsonObject& args);
		QJsonObject ToolSetPlanarMirror(const QJsonObject& args);
		QJsonObject ToolConfigureSmokeSimulation(const QJsonObject& args);
		QJsonObject ToolGetRenderCapabilities(const QJsonObject& args);
		QJsonObject ToolSetRenderSettings(const QJsonObject& args);
		QJsonObject ToolGetShaderGraph(const QJsonObject& args);
		QJsonObject ToolSetShaderGraph(const QJsonObject& args);
		QJsonObject ToolDuplicateShaderGraphNodes(const QJsonObject& args);
		QJsonObject ToolExportShaderGraph(const QJsonObject& args);
		QJsonObject ToolImportShaderGraph(const QJsonObject& args);
		QJsonObject ToolListMaterialPresets();
		QJsonObject ToolApplyMaterialPreset(const QJsonObject& args);
		QJsonObject ToolGetColorGrading();
		QJsonObject ToolSetColorGrading(const QJsonObject& args);
		QJsonObject ToolGetGradePreset(const QJsonObject& args);
		QJsonObject ToolApplyGradePreset(const QJsonObject& args);
		QJsonObject ToolExportGradePreset(const QJsonObject& args);
		QJsonObject ToolImportGradePreset(const QJsonObject& args);
		QJsonObject ToolListGradePresets();
		QJsonObject ToolApplyNamedGradePreset(const QJsonObject& args);
		QJsonObject ToolCreateLightingRig(const QJsonObject& args);
		QJsonObject ToolCreateCameraRig(const QJsonObject& args);
		QJsonObject ToolGetLensPresets();
		QJsonObject ToolApplyLensPreset(const QJsonObject& args);
		QJsonObject ToolShiftKeyframes(const QJsonObject& args);
		QJsonObject ToolAlignTimelines(const QJsonObject& args);
		QJsonObject ToolSyncMarkersToAudioPeaks(const QJsonObject& args);
		QJsonObject ToolRenderPreflight(const QJsonObject& args);
		QJsonObject ToolIntrospectCapabilities();
		QJsonObject ToolGetSceneSnapshot(const QJsonObject& args);
		QJsonObject ToolBatchExecute(const QJsonObject& args);
		QJsonObject ToolConfigureHdriEnvironment(const QJsonObject& args);
		QJsonObject ToolRetargetPose(const QJsonObject& args);
		QJsonObject ToolSmoothKeyframes(const QJsonObject& args);
		QJsonObject ToolSampleTimelineMotion(const QJsonObject& args);
		QJsonObject ToolRenderContactSheet(const QJsonObject& args);
		QJsonObject ToolProjectCheckpoint(const QJsonObject& args);
		QJsonObject ToolListMotionPresets();
		QJsonObject ToolApplyMotionPreset(const QJsonObject& args);
		QJsonObject ToolCheckCameraVisibility(const QJsonObject& args);
		QJsonObject ToolCheckShotContinuity(const QJsonObject& args);
		QJsonObject ToolProductionManifest(const QJsonObject& args);
		QJsonObject ToolCompileShaderGraphIr(const QJsonObject& args);
		QJsonObject ToolValidateRigDag(const QJsonObject& args);
		QJsonObject ToolApplySpringDynamics(const QJsonObject& args);
		QJsonObject ToolLockFootContact(const QJsonObject& args);
		QJsonObject ToolAnalyzeMotionClearance(const QJsonObject& args);
		QJsonObject ToolConfigureAudioEnvelope(const QJsonObject& args);
		QJsonObject ToolEvaluatePhysicalLighting(const QJsonObject& args);
		QJsonObject ToolPlanWorldStreaming(const QJsonObject& args);
		QJsonObject ToolProjectAction(const QJsonObject& args);
		QJsonObject ToolImportAsset(const QJsonObject& args);
		QJsonObject ToolImportAssetToScene(const QJsonObject& args);
		QJsonObject ToolExportRig(const QJsonObject& args);
		QJsonObject ToolExportWorldSchematic(const QJsonObject& args);
		QJsonObject ToolBindResource(const QJsonObject& args);
		QJsonObject ToolGetAudioWaveform(const QJsonObject& args);
		QJsonObject ToolConfigureAudioClip(const QJsonObject& args);
		QJsonObject ToolSetAudioClipGains(const QJsonObject& args);
		QJsonObject ToolSetAudioClipRanges(const QJsonObject& args);
		QJsonObject ToolMoveAudioClips(const QJsonObject& args);
		QJsonObject ToolRetimeKeyframes(const QJsonObject& args);
		QJsonObject ToolMoveExistingKeys(const QJsonObject& args, bool audioOnly);
		QJsonObject ToolListAudioClips(const QJsonObject& args);
		QJsonObject ToolTimelineMarkers(const QJsonObject& args);
		QJsonObject ToolGetAudioTrackMeter(const QJsonObject& args);
		QJsonObject ToolAudioSpatial(const QJsonObject& args, bool apply);
		QJsonObject ToolListResources();
		QJsonObject ToolGetAssetDiagnostics(const QJsonObject& args);
		QJsonObject ToolHistoryAction(const QJsonObject& args);
		QJsonObject ToolCaptureViewport(const QJsonObject& args);
		QJsonObject ToolGetShotContext(const QJsonObject& args);
		QJsonObject ToolRenderCameraFrame(const QJsonObject& args);
		QJsonObject ToolExportRenderPasses(const QJsonObject& args);
		QJsonObject ToolExportVideo(const QJsonObject& args);
		QJsonObject ToolExportImageSequence(const QJsonObject& args);
		QJsonObject ToolRenderQueueAdd(const QJsonObject& args);
		QJsonObject ToolRenderQueueControl(const QJsonObject& args);
		QJsonObject RenderQueueStatus() const;
		struct RenderQueueEntry
		{
			QString id, projectPath, outputPath, temporaryPath, error;
			QStringList retainedTemporaryPaths;
			QByteArray projectDigest;
			QJsonObject options;
			enum class Phase { Pending, Running, Succeeded, Failed, Cancelled };
			Phase phase = Phase::Pending;
			qulonglong nativeId = 0, frames = 0, total = 0;
			int attempts = 0;
		};
		QVector<RenderQueueEntry> renderQueue;
		qulonglong renderQueueNextId = 0;
		int renderQueueActive = -1;
		bool renderQueueRunning = false;
		QString renderQueuePauseReason;
		QString renderQueueManifestPath, renderQueuePersistenceError;
		bool renderQueuePersistenceBlocked = false;
		std::unique_ptr<QLockFile> renderQueueManifestLock;
		QElapsedTimer renderQueueCheckpoint;
		bool PersistRenderQueue();
		QPointer<QDialog> renderQueueDialog;
		QJsonObject ToolListEnums();

		QTcpServer* server = nullptr;
		quint16 listenPort = DefaultPort;
		QByteArray authToken;
		struct Connection
		{
			QByteArray buffer;
			McpHttp::Request request;
			QTimer* timeout = nullptr;
			bool handled = false;
		};
		QHash<QTcpSocket*, Connection> buffers;
		bool dispatching = false;
	};
}
