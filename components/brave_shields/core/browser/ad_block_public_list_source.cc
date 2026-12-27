// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/components/brave_shields/core/browser/ad_block_public_list_source.h"

#include <algorithm>
#include <cstdint>
#include <utility>

#include "base/barrier_callback.h"
#include "base/check.h"
#include "base/check_op.h"
#include "base/containers/fixed_flat_map.h"
#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/values.h"
#include "brave/components/brave_shields/core/common/brave_shield_constants.h"
#include "components/crx_file/id_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"

namespace brave_shields {

struct AdBlockPublicListSource::Version {
  // Empty if there is none.
  base::FilePath path;
  base::Time updated;
  // Only for the catalog.
  std::string catalog_json;
  // Whether all the sources were available.
  bool is_complete = false;
};

namespace {

constexpr char kCatalogUrl[] =
    "https://raw.githubusercontent.com/brave/adblock-resources/master/"
    "filter_lists/list_catalog.json";
constexpr char kBraveResourcesUrl[] =
    "https://raw.githubusercontent.com/brave/adblock-resources/master/dist/"
    "resources.json";

constexpr char kCatalogFile[] = "list_catalog.json";
constexpr char kResourcesFile[] = "resources.json";
constexpr char kListFile[] = "list.txt";

constexpr base::TimeDelta kUpdateInterval = base::Days(1);
// How often to look for components that are missing or old. This is also the
// longest wait before a failed download is tried again.
constexpr base::TimeDelta kCheckInterval = base::Hours(1);
constexpr int64_t kMaxDownloadSize = 32 * 1024 * 1024;

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("brave_ad_block_public_lists", R"(
      semantics {
        sender: "Brave Shields"
        description:
          "Downloads the ad-block filter lists from their public addresses, in "
          "builds that can't get them from Brave's component server."
        trigger: "Once a day, and when the user asks for an update."
        data: "Static GET requests. No browsing data or credentials are sent."
        destination: WEBSITE
      }
      policy {
        cookies_allowed: NO
        setting: "Lists can be turned off in the Shields content filters."
      }
    )");

// The same values that Brave uses to build its components. Both branches of
// any other condition are kept.
constexpr auto kConditions = base::MakeFixedFlatMap<std::string_view, bool>({
    {"adguard", false},
    {"adguard_app_android", false},
    {"adguard_app_ios", false},
    {"adguard_app_mac", false},
    {"adguard_app_windows", false},
    {"adguard_ext_android_cb", false},
    {"adguard_ext_chromium", true},
    {"adguard_ext_edge", false},
    {"adguard_ext_firefox", false},
    {"adguard_ext_opera", true},
    {"adguard_ext_safari", false},
    {"cap_html_filtering", false},
    {"cap_user_stylesheet", true},
    {"env_chromium", true},
    {"env_devbuild", false},
    {"env_edge", false},
    {"env_firefox", false},
    {"env_legacy", false},
    {"env_safari", false},
    {"ext_abp", false},
    {"ext_devbuild", false},
    {"ext_ublock", true},
    {"false", false},
});

enum class Kind { kCatalog, kResources, kFilterList };

AdBlockPublicListSource* g_instance = nullptr;

Kind KindOf(const std::string& component_id) {
  if (component_id == crx_file::id_util::GenerateIdFromHash(
                          kAdBlockFilterListCatalogComponentPublicKeySHA256)) {
    return Kind::kCatalog;
  }
  if (component_id == crx_file::id_util::GenerateIdFromHash(
                          kAdBlockResourceComponentPublicKeySHA256)) {
    return Kind::kResources;
  }
  return Kind::kFilterList;
}

const char* FileNameOf(Kind kind) {
  switch (kind) {
    case Kind::kCatalog:
      return kCatalogFile;
    case Kind::kResources:
      return kResourcesFile;
    case Kind::kFilterList:
      return kListFile;
  }
}

// Finds the newest version and deletes the others. Versions are directories
// named after the time of their download, in seconds.
AdBlockPublicListSource::Version FindStored(const base::FilePath& component_dir,
                                            Kind kind) {
  AdBlockPublicListSource::Version version;
  int64_t newest = 0;
  std::vector<base::FilePath> all;
  base::FileEnumerator enumerator(component_dir, /*recursive=*/false,
                                  base::FileEnumerator::DIRECTORIES);
  for (base::FilePath path = enumerator.Next(); !path.empty();
       path = enumerator.Next()) {
    int64_t seconds = 0;
    if (base::StringToInt64(path.BaseName().MaybeAsASCII(), &seconds) &&
        seconds > newest &&
        base::PathExists(path.AppendASCII(FileNameOf(kind)))) {
      newest = seconds;
      version.path = path;
    }
    all.push_back(std::move(path));
  }
  for (const auto& path : all) {
    if (path != version.path) {
      base::DeletePathRecursively(path);
    }
  }
  if (version.path.empty()) {
    return version;
  }
  version.updated = base::Time::UnixEpoch() + base::Seconds(newest);
  if (kind == Kind::kCatalog) {
    base::ReadFileToString(version.path.AppendASCII(kCatalogFile),
                           &version.catalog_json);
  }
  return version;
}

std::optional<std::string> ReadSource(
    const AdBlockPublicListSource::Source& source,
    const base::FilePath& temp_path,
    Kind kind,
    const std::string& builtin_resources) {
  std::string data;
  if (temp_path.empty() || !base::ReadFileToString(temp_path, &data)) {
    return std::nullopt;
  }
  switch (kind) {
    case Kind::kCatalog:
      if (AdBlockPublicListSource::ParseCatalogSources(data).empty()) {
        return std::nullopt;
      }
      return data;
    case Kind::kResources:
      return AdBlockPublicListSource::MergeResources(builtin_resources, data);
    case Kind::kFilterList:
      return AdBlockPublicListSource::PreprocessList(data,
                                                     source.is_brave_list);
  }
}

// Makes a new version from the downloaded files, and deletes them. If some are
// missing, does so only when `allow_incomplete`.
AdBlockPublicListSource::Version BuildVersion(
    const base::FilePath& component_dir,
    Kind kind,
    const std::vector<AdBlockPublicListSource::Source>& sources,
    const std::vector<base::FilePath>& temp_paths,
    const std::string& builtin_resources,
    bool allow_incomplete) {
  CHECK_EQ(sources.size(), temp_paths.size());
  std::string content;
  size_t available = 0;
  for (size_t i = 0; i < sources.size(); ++i) {
    std::optional<std::string> part =
        ReadSource(sources[i], temp_paths[i], kind, builtin_resources);
    if (!temp_paths[i].empty()) {
      base::DeleteFile(temp_paths[i]);
    }
    if (part) {
      ++available;
      base::StrAppend(&content, {*part, "\n"});
    } else {
      LOG(WARNING) << "Ad-block source not available: " << sources[i].url;
    }
  }

  AdBlockPublicListSource::Version version;
  const bool is_complete = available == sources.size();
  if (!is_complete && kind == Kind::kResources) {
    // The scriptlets of uBlock Origin are enough for most lists.
    content = builtin_resources;
  }
  if (content.empty() || (!is_complete && !allow_incomplete)) {
    return version;
  }

  // An incomplete version is due for an update at the next check.
  const base::Time updated =
      is_complete ? base::Time::Now() : base::Time::Now() - kUpdateInterval;
  const base::FilePath path = component_dir.AppendASCII(
      base::NumberToString((updated - base::Time::UnixEpoch()).InSeconds()));
  const base::FilePath file = path.AppendASCII(FileNameOf(kind));
  const base::FilePath unfinished_file = file.AddExtensionASCII("tmp");
  if (base::PathExists(path) || !base::CreateDirectory(path) ||
      !base::WriteFile(unfinished_file, content) ||
      !base::ReplaceFile(unfinished_file, file, nullptr)) {
    LOG(ERROR) << "Could not write " << file;
    return version;
  }
  version.path = path;
  version.updated = updated;
  version.is_complete = is_complete;
  if (kind == Kind::kCatalog) {
    version.catalog_json = std::move(content);
  }
  return version;
}

}  // namespace

struct AdBlockPublicListSource::Component {
  void FinishUpdate(bool success) {
    is_updating = false;
    for (auto& on_finished : std::exchange(on_update_finished, {})) {
      std::move(on_finished).Run(success);
    }
  }

  Kind kind = Kind::kFilterList;
  ReadyCallback callback;

  // The version on disk. `is_loaded` says that it was looked for.
  bool is_loaded = false;
  base::FilePath path;
  base::Time updated;

  bool is_updating = false;
  std::vector<Source> sources;
  std::vector<std::unique_ptr<network::SimpleURLLoader>> loaders;
  std::vector<base::FilePath> temp_paths;
  size_t pending = 0;
  std::vector<base::OnceCallback<void(bool)>> on_update_finished;

  base::WeakPtrFactory<Component> weak_factory{this};
};

AdBlockPublicListSource::AdBlockPublicListSource(
    const base::FilePath& dir,
    URLLoaderFactoryGetter url_loader_factory_getter,
    BuiltinResourcesGetter builtin_resources_getter)
    : dir_(dir),
      url_loader_factory_getter_(std::move(url_loader_factory_getter)),
      builtin_resources_getter_(std::move(builtin_resources_getter)),
      file_task_runner_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN})) {
  CHECK(!g_instance);
  g_instance = this;
  timer_.Start(FROM_HERE, kCheckInterval, this,
               &AdBlockPublicListSource::CheckForUpdates);
}

AdBlockPublicListSource::~AdBlockPublicListSource() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  g_instance = nullptr;
}

// static
AdBlockPublicListSource* AdBlockPublicListSource::Get() {
  return g_instance;
}

void AdBlockPublicListSource::Register(const std::string& component_id,
                                       ReadyCallback callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  // Replaces an earlier registration, and cancels its downloads.
  Unregister(component_id);

  auto component = std::make_unique<Component>();
  component->kind = KindOf(component_id);
  component->callback = std::move(callback);
  file_task_runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&FindStored, dir_.AppendASCII(component_id),
                     component->kind),
      base::BindOnce(&AdBlockPublicListSource::OnStoredFound,
                     weak_factory_.GetWeakPtr(),
                     component->weak_factory.GetWeakPtr()));
  components_[component_id] = std::move(component);
}

void AdBlockPublicListSource::Unregister(const std::string& component_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto it = components_.find(component_id);
  if (it == components_.end()) {
    return;
  }
  std::unique_ptr<Component> component = std::move(it->second);
  components_.erase(it);
  component->FinishUpdate(false);
}

void AdBlockPublicListSource::OnStoredFound(base::WeakPtr<Component> component,
                                            Version version) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!component) {
    return;
  }
  component->is_loaded = true;
  if (!version.path.empty()) {
    UseVersion(component, version);
  }
  CheckForUpdates();
}

void AdBlockPublicListSource::UseVersion(base::WeakPtr<Component> component,
                                         const Version& version) {
  component->path = version.path;
  component->updated = version.updated;
  if (component->kind == Kind::kCatalog) {
    // Before the callback, which registers the lists.
    list_sources_ = ParseCatalogSources(version.catalog_json);
  }
  // Older versions are deleted by the reader, or by the next FindStored().
  component->callback.Run(version.path);
}

void AdBlockPublicListSource::CheckForUpdates() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  const base::Time now = base::Time::Now();
  std::vector<std::string> due;
  for (const auto& [component_id, component] : components_) {
    // A date in the future comes from a clock that was wrong.
    if (component->is_loaded &&
        (component->path.empty() || component->updated > now ||
         now - component->updated >= kUpdateInterval)) {
      due.push_back(component_id);
    }
  }
  for (const auto& component_id : due) {
    Update(component_id);
  }
}

void AdBlockPublicListSource::UpdateAll(
    base::OnceCallback<void(bool)> callback) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  std::vector<std::string> component_ids;
  for (const auto& [component_id, component] : components_) {
    component_ids.push_back(component_id);
  }
  auto barrier = base::BarrierCallback<bool>(
      component_ids.size(), base::BindOnce([](std::vector<bool> results) {
                              return std::ranges::all_of(
                                  results, [](bool ok) { return ok; });
                            }).Then(std::move(callback)));
  for (const auto& component_id : component_ids) {
    auto it = components_.find(component_id);
    if (it == components_.end()) {
      barrier.Run(false);
      continue;
    }
    it->second->on_update_finished.push_back(barrier);
    Update(component_id);
  }
}

void AdBlockPublicListSource::Update(const std::string& component_id) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  auto it = components_.find(component_id);
  if (it == components_.end() || it->second->is_updating) {
    return;
  }
  Component& component = *it->second;

  switch (component.kind) {
    case Kind::kCatalog:
      component.sources = {{GURL(kCatalogUrl), true}};
      break;
    case Kind::kResources:
      component.sources = {{GURL(kBraveResourcesUrl), true}};
      break;
    case Kind::kFilterList: {
      auto sources = list_sources_.find(component_id);
      component.sources = sources == list_sources_.end() ? std::vector<Source>()
                                                         : sources->second;
      break;
    }
  }

  auto url_loader_factory = url_loader_factory_getter_.Run();
  if (component.sources.empty() || !url_loader_factory) {
    component.FinishUpdate(false);
    return;
  }

  component.is_updating = true;
  component.pending = component.sources.size();
  component.temp_paths.assign(component.sources.size(), base::FilePath());
  for (size_t i = 0; i < component.sources.size(); ++i) {
    auto request = std::make_unique<network::ResourceRequest>();
    request->url = component.sources[i].url;
    request->credentials_mode = network::mojom::CredentialsMode::kOmit;
    auto loader = network::SimpleURLLoader::Create(std::move(request),
                                                   kTrafficAnnotation);
    loader->SetRetryOptions(1,
                            network::SimpleURLLoader::RETRY_ON_NETWORK_CHANGE);
    loader->DownloadToTempFile(
        url_loader_factory.get(),
        base::BindOnce(&AdBlockPublicListSource::OnDownloaded,
                       weak_factory_.GetWeakPtr(), component_id,
                       component.weak_factory.GetWeakPtr(), i),
        kMaxDownloadSize);
    component.loaders.push_back(std::move(loader));
  }
}

void AdBlockPublicListSource::OnDownloaded(const std::string& component_id,
                                           base::WeakPtr<Component> component,
                                           size_t index,
                                           base::FilePath temp_path) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!component) {
    return;
  }
  component->temp_paths[index] = std::move(temp_path);
  if (--component->pending > 0) {
    return;
  }

  file_task_runner_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&BuildVersion, dir_.AppendASCII(component_id),
                     component->kind, component->sources, component->temp_paths,
                     component->kind == Kind::kResources
                         ? builtin_resources_getter_.Run()
                         : std::string(),
                     /*allow_incomplete=*/component->path.empty()),
      base::BindOnce(&AdBlockPublicListSource::OnBuilt,
                     weak_factory_.GetWeakPtr(), component));
}

void AdBlockPublicListSource::OnBuilt(base::WeakPtr<Component> component,
                                      Version version) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (!component) {
    return;
  }
  component->loaders.clear();
  if (!version.path.empty()) {
    UseVersion(component, version);
  }
  // The callback may have replaced the component.
  if (component) {
    component->FinishUpdate(version.is_complete);
  }
}

// static
std::optional<std::string> AdBlockPublicListSource::PreprocessList(
    std::string_view list,
    bool is_brave_list) {
  enum class State { kKeep, kDrop, kAlwaysKeep, kAlwaysDrop };
  std::vector<State> stack;
  std::string output;
  output.reserve(list.size());

  // An error page instead of a list.
  if (base::TrimWhitespaceASCII(list, base::TRIM_LEADING).starts_with('<')) {
    return std::nullopt;
  }

  for (std::string_view raw_line : base::SplitStringPiece(
           list, "\n", base::KEEP_WHITESPACE, base::SPLIT_WANT_ALL)) {
    const std::string_view line =
        base::TrimWhitespaceASCII(raw_line, base::TRIM_ALL);
    const bool is_dropped =
        !stack.empty() &&
        (stack.back() == State::kDrop || stack.back() == State::kAlwaysDrop);

    if (line.starts_with("!#if ")) {
      std::string_view condition = line.substr(5);
      const bool is_negated = condition.starts_with('!');
      if (is_negated) {
        condition.remove_prefix(1);
      }
      auto it = kConditions.find(condition);
      if (is_dropped) {
        stack.push_back(State::kAlwaysDrop);
      } else if (it == kConditions.end()) {
        stack.push_back(State::kAlwaysKeep);
      } else {
        stack.push_back(it->second != is_negated ? State::kKeep : State::kDrop);
      }
    } else if (line == "!#else") {
      if (stack.empty()) {
        return std::nullopt;
      }
      if (stack.back() == State::kKeep) {
        stack.back() = State::kDrop;
      } else if (stack.back() == State::kDrop) {
        stack.back() = State::kKeep;
      }
    } else if (line == "!#endif") {
      if (stack.empty()) {
        return std::nullopt;
      }
      stack.pop_back();
    } else if (!is_dropped && !line.empty() &&
               (is_brave_list ||
                line.find("+js(brave-") == std::string_view::npos)) {
      base::StrAppend(&output, {line, "\n"});
    }
  }

  if (!stack.empty() || output.empty()) {
    return std::nullopt;
  }
  return output;
}

// static
std::map<std::string, std::vector<AdBlockPublicListSource::Source>>
AdBlockPublicListSource::ParseCatalogSources(const std::string& catalog_json) {
  std::map<std::string, std::vector<Source>> result;
  std::optional<base::ListValue> catalog = base::JSONReader::ReadList(
      catalog_json, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!catalog) {
    return result;
  }
  for (const auto& item : *catalog) {
    const auto* entry = item.GetIfDict();
    if (!entry) {
      continue;
    }
    const auto* component_id =
        entry->FindStringByDottedPath("list_text_component.component_id");
    const auto* sources = entry->FindList("sources");
    // The id becomes the name of a directory.
    if (!component_id || !crx_file::id_util::IdIsValid(*component_id) ||
        !sources) {
      continue;
    }
    const auto* entry_title = entry->FindString("title");
    std::vector<Source> parsed;
    for (const auto& source_item : *sources) {
      const auto* source = source_item.GetIfDict();
      const auto* url = source ? source->FindString("url") : nullptr;
      if (!url || !GURL(*url).SchemeIs("https")) {
        continue;
      }
      const auto* title = source->FindString("title");
      if (!title || title->empty()) {
        title = entry_title;
      }
      const bool is_brave_list = title && (title->starts_with("Brave ") ||
                                           *title == "Experimental ad blocker");
      parsed.push_back({GURL(*url), is_brave_list});
    }
    if (!parsed.empty()) {
      result[*component_id] = std::move(parsed);
    }
  }
  return result;
}

// static
std::optional<std::string> AdBlockPublicListSource::MergeResources(
    const std::string& builtin,
    const std::string& brave) {
  auto merged =
      base::JSONReader::ReadList(builtin, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  auto added =
      base::JSONReader::ReadList(brave, base::JSON_PARSE_CHROMIUM_EXTENSIONS);
  if (!merged || !added || added->empty()) {
    return std::nullopt;
  }
  for (auto& item : *added) {
    merged->Append(std::move(item));
  }
  return base::WriteJson(*merged);
}

}  // namespace brave_shields
