#include "Mcp/ProductionManifest.hpp"
#include <cassert>

using CppProject::Mcp::ValidateProductionManifest;

static QJsonObject shot(const QString& id, double start = 0, double end = 8)
{
    return {{"id", id}, {"frame_start", start}, {"frame_end", end}, {"review_status", "draft"}};
}

static QJsonObject manifest(QJsonArray shots)
{
    return {{"version", 1}, {"title", "manifest"}, {"shots", shots}};
}

int main()
{
    QString error;
    assert(ValidateProductionManifest(manifest({shot("first"), shot("second", 8, 16), shot("shot with spaces", 16, 24)}), error));
    assert(error.isEmpty());

    for (const auto& padded : {QString(" second "), QString("second "), QString(" second"), QString("\tsecond\n")})
    {
        assert(!ValidateProductionManifest(manifest({shot("first"), shot(padded, 8, 16)}), error));
        assert(error == "shot id must not have surrounding whitespace");
    }

    assert(!ValidateProductionManifest(manifest({shot("first"), shot("first", 8, 16)}), error));
    assert(error == "each shot requires a unique non-empty id");
    assert(!ValidateProductionManifest(manifest({shot("")}), error));
    assert(error == "each shot requires a unique non-empty id");
    assert(!ValidateProductionManifest(manifest({shot("first", 8, 8)}), error));
    assert(error.contains("frame_start < frame_end"));
    assert(ValidateProductionManifest(manifest({shot("first"), shot("second", 8, 16)}), error));
    assert(error.isEmpty());
}
