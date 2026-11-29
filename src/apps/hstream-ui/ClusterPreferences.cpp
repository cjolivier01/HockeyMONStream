#include "src/apps/hstream-ui/ClusterPreferences.h"

#include <QtCore/QDir>
#include <QtCore/QJsonArray>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <stdexcept>
#include "hstream/src/libs/common/UserConfig.h"

namespace {
QString preferenceFile() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
      .filePath("hstream-ui/settings.ini");
}
QJsonValue jsonValue(const YAML::Node& value, int depth = 0) {
  if (depth > 64)
    throw std::runtime_error("User configuration exceeds the workflow nesting limit");
  if (!value || value.IsNull())
    return QJsonValue(QJsonValue::Null);
  if (value.IsMap()) {
    QJsonObject result;
    for (const auto& child : value)
      result.insert(QString::fromStdString(child.first.as<std::string>()), jsonValue(child.second, depth + 1));
    return result;
  }
  if (value.IsSequence()) {
    QJsonArray result;
    for (const auto& child : value)
      result.append(jsonValue(child, depth + 1));
    return result;
  }
  // Preserve exact scalar spelling. Native YAML readers perform the same typed
  // conversions as for the original overlay; quoted paths remain untouched.
  return QString::fromStdString(value.as<std::string>());
}

} // namespace

void ApplyClusterPreference(YAML::Node settings) {
  const QString registry = QSettings(preferenceFile(), QSettings::IniFormat).value("cluster/registry").toString();
  if (!registry.isEmpty())
    settings["workflow"]["registry"] = registry.toStdString();
}

void RememberCluster(const QString& registry) {
  QSettings settings(preferenceFile(), QSettings::IniFormat);
  settings.setValue("cluster/registry", registry);
  settings.sync();
  if (settings.status() != QSettings::NoError)
    throw std::runtime_error("Could not remember the selected computers");
}

QJsonObject WorkflowUserSnapshot() {
  const auto snapshot = hm::user_config::load_snapshot();
  if (!snapshot.ok())
    throw std::runtime_error(snapshot.status().ToString());
  return {
      {"schema", 1},
      {"source_path", QString::fromStdString(snapshot->path.string())},
      {"values", jsonValue(snapshot->values)}};
}
