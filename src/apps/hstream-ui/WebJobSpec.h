#pragma once

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <filesystem>
#include <string>

namespace hm::web {
inline constexpr std::size_t kMaximumRequestBytes = 16 * 1024 * 1024;
inline constexpr std::size_t kMaximumResultBytes = 32 * 1024 * 1024;
QJsonObject Capabilities();
struct Request {
  std::filesystem::path root;
  std::filesystem::path game;
  std::string run_id;
  std::string operation;
  QJsonObject payload;
  // Operator-controlled runtime paths, supplied by the worker, never by a browser.
  QJsonObject runtime;
  QJsonArray authorized_media;
  // Present only for a supervisor-admitted distributed attempt. Legacy local
  // requests and receipts retain their exact inode-based identity contract.
  QJsonObject workflow;
};
Request LoadRequest(const std::filesystem::path& path);
std::filesystem::path Contained(const std::filesystem::path& root, const QString& relative, bool must_exist = true);
QJsonObject ReadObject(const std::filesystem::path& path, std::size_t maximum = kMaximumRequestBytes);
void WriteObject(const std::filesystem::path& path, const QJsonObject& value);
// One record of a live session on the run's log, where the web supervisor
// parses every line that begins with `name`: the name, a space and the object
// as compact JSON, on a line of its own, written while both streams are
// locked (hm::WriteRuntimeRecord). hstream-web-job has none of hstream-cli's
// stream set-up. An authored reel's threads open devices that the SDK
// announces on stdout, and a record inserted into std::cout in pieces can
// take that line behind its name; a source camera's event that starts no
// line of its own can begin inside another thread's diagnostic.
void WriteRecord(const char* name, const QJsonObject& value);
QJsonObject Artifact(const Request& request, const std::filesystem::path& path, const QString& kind);
QString RequiredString(const QJsonObject& value, const QString& key, int maximum = 1024);
double Number(const QJsonObject& value, const QString& key, double minimum, double maximum, double fallback);
std::string Relative(const Request& request, const std::filesystem::path& path);
} // namespace hm::web
