#pragma once
#include <functional>
#include "src/apps/hstream-ui/WebJobSpec.h"
namespace YAML {
class Node;
}
namespace hm::web {
QString ExportSavedCalibrationPreview(
    const Request& request,
    QJsonArray& artifacts,
    const std::function<bool()>& cancelled = {});
QJsonObject ReadSavedCalibrationStill(
    const Request& request,
    QJsonArray& artifacts,
    const std::function<bool()>& cancelled,
    const std::function<bool(const YAML::Node&)>& geometry_matches);
QJsonObject RunSavedCalibration(const Request& request, QJsonArray& artifacts, const std::function<bool()>& cancelled);
} // namespace hm::web
