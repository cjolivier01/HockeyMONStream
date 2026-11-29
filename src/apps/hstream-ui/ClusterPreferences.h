#pragma once

#include <yaml-cpp/yaml.h>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

// Insert desktop-wide cluster choices after user defaults and before the game's
// explicit overrides. Selecting a cluster must never opt a user into a different tuning file.
void ApplyClusterPreference(YAML::Node settings);
void RememberCluster(const QString& registry);
QJsonObject WorkflowUserSnapshot();
