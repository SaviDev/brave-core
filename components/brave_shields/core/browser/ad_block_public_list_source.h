// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_COMPONENTS_BRAVE_SHIELDS_CORE_BROWSER_AD_BLOCK_PUBLIC_LIST_SOURCE_H_
#define BRAVE_COMPONENTS_BRAVE_SHIELDS_CORE_BROWSER_AD_BLOCK_PUBLIC_LIST_SOURCE_H_

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/sequence_checker.h"
#include "base/task/sequenced_task_runner.h"
#include "base/timer/timer.h"
#include "url/gurl.h"

namespace network {
class SharedURLLoaderFactory;
}  // namespace network

namespace brave_shields {

// Provides the ad-block components (list catalog, filter lists and scriptlets)
// from the public addresses they are made from, for builds that have no Brave
// services key and so get nothing from the component server. While an instance
// exists, ad_block_component_installer.cc uses it instead of the component
// updater.
class AdBlockPublicListSource {
 public:
  using ReadyCallback = base::RepeatingCallback<void(const base::FilePath&)>;
  using URLLoaderFactoryGetter =
      base::RepeatingCallback<scoped_refptr<network::SharedURLLoaderFactory>()>;
  using BuiltinResourcesGetter = base::RepeatingCallback<std::string()>;

  struct Source {
    GURL url;
    // Lists made by Brave can use Brave's own scriptlets, others can't.
    bool is_brave_list = false;
  };

  // A version of a component on disk, and the result of building one.
  struct Version;

  AdBlockPublicListSource(const base::FilePath& dir,
                          URLLoaderFactoryGetter url_loader_factory_getter,
                          BuiltinResourcesGetter builtin_resources_getter);
  AdBlockPublicListSource(const AdBlockPublicListSource&) = delete;
  AdBlockPublicListSource& operator=(const AdBlockPublicListSource&) = delete;
  ~AdBlockPublicListSource();

  // The existing instance, or null.
  static AdBlockPublicListSource* Get();

  // Runs `callback` with the directory of the component as soon as it is on
  // disk, and again with a new directory after each update.
  void Register(const std::string& component_id, ReadyCallback callback);
  void Unregister(const std::string& component_id);

  // Downloads all registered components now. `callback` gets false if any of
  // them could not be updated.
  void UpdateAll(base::OnceCallback<void(bool)> callback);

  // Keeps the lines meant for Brave, following the `!#if` directives. Returns
  // nullopt if the text is not a whole list.
  static std::optional<std::string> PreprocessList(std::string_view list,
                                                   bool is_brave_list);

  // Sources of each component in the catalog, by component id.
  static std::map<std::string, std::vector<Source>> ParseCatalogSources(
      const std::string& catalog_json);

  // Joins two JSON lists of resources. Returns nullopt if either is not valid.
  static std::optional<std::string> MergeResources(const std::string& builtin,
                                                   const std::string& brave);

 private:
  struct Component;

  void OnStoredFound(base::WeakPtr<Component> component, Version version);
  void CheckForUpdates();
  void Update(const std::string& component_id);
  void OnDownloaded(const std::string& component_id,
                    base::WeakPtr<Component> component,
                    size_t index,
                    base::FilePath temp_path);
  void OnBuilt(base::WeakPtr<Component> component, Version version);
  void UseVersion(base::WeakPtr<Component> component, const Version& version);

  const base::FilePath dir_;
  URLLoaderFactoryGetter url_loader_factory_getter_;
  BuiltinResourcesGetter builtin_resources_getter_;
  scoped_refptr<base::SequencedTaskRunner> file_task_runner_;

  std::map<std::string, std::unique_ptr<Component>> components_;
  std::map<std::string, std::vector<Source>> list_sources_;
  base::RepeatingTimer timer_;

  SEQUENCE_CHECKER(sequence_checker_);
  base::WeakPtrFactory<AdBlockPublicListSource> weak_factory_{this};
};

}  // namespace brave_shields

#endif  // BRAVE_COMPONENTS_BRAVE_SHIELDS_CORE_BROWSER_AD_BLOCK_PUBLIC_LIST_SOURCE_H_
