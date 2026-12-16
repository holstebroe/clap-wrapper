#pragma once

/*
    Factory presets of a CLAP plugin, as the wrapper sees them

    This file is part of the clap-wrappers project which is released under MIT License.
    See file LICENSE or go to https://github.com/free-audio/clap-wrapper for full license details.

    The plugin's clap_preset_discovery_factory is asked for the presets in its "plugin" locations (the kind
    CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, loaded with clap_plugin_preset_load::from_location and a load key). A
    wrapper that has only a flat list of programs (VST3's program list) shows these. Presets of file locations
    (a user's folder) are not listed: such a list cannot grow while the plugin runs.

    A preset's categories are the features it names that the plugin descriptor does not (the descriptor's own
    features describe the plugin, not the preset), in the order given.
*/

#include <clap/clap.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace Clap::Presets
{
struct Entry
{
  std::string name;
  std::string loadKey;
  std::vector<std::string> categories;

  // "Category / Name" with the first category, or the name alone
  std::string displayName() const
  {
    return categories.empty() ? name : categories.front() + " / " + name;
  }
};

namespace detail
{
struct Collector
{
  const clap_plugin_descriptor_t *desc = nullptr;
  std::vector<Entry> entries;
  bool open = false;   // a begin_preset is pending
  bool forUs = false;  // the pending preset names this plugin
  Entry pending;

  void finish()
  {
    if (open && forUs && !pending.loadKey.empty()) entries.push_back(std::move(pending));
    open = forUs = false;
    pending = Entry{};
  }
  bool isDescriptorFeature(const char *f) const
  {
    if (!desc || !desc->features) return false;
    for (auto p = desc->features; *p; ++p)
      if (!std::strcmp(*p, f)) return true;
    return false;
  }
};
}  // namespace detail

// All the factory presets of `desc` that the entry's preset discovery lists in plugin locations; empty when the
// plugin has none. Main thread.
inline std::vector<Entry> listFactoryPresets(const clap_plugin_entry_t *entry,
                                             const clap_plugin_descriptor_t *desc)
{
  using detail::Collector;
  if (!entry || !entry->get_factory || !desc) return {};
  auto *factory = static_cast<const clap_preset_discovery_factory_t *>(
      entry->get_factory(CLAP_PRESET_DISCOVERY_FACTORY_ID));
  if (!factory || !factory->count || !factory->get_descriptor || !factory->create) return {};

  struct Indexer
  {
    int pluginLocations = 0;
  } index;

  clap_preset_discovery_indexer_t indexer{};
  indexer.clap_version = CLAP_VERSION;
  indexer.name = "CLAP-As-VST3-Wrapper";
  indexer.vendor = "clap-wrapper";
  indexer.url = "";
  indexer.version = "0";
  indexer.indexer_data = &index;
  indexer.declare_filetype = [](const clap_preset_discovery_indexer_t *,
                                const clap_preset_discovery_filetype_t *) { return true; };
  indexer.declare_location =
      [](const clap_preset_discovery_indexer_t *ix, const clap_preset_discovery_location_t *l)
  {
    if (l && l->kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN)
      ++static_cast<Indexer *>(ix->indexer_data)->pluginLocations;
    return true;
  };
  indexer.declare_soundpack = [](const clap_preset_discovery_indexer_t *,
                                 const clap_preset_discovery_soundpack_t *) { return true; };
  indexer.get_extension = [](const clap_preset_discovery_indexer_t *, const char *) -> const void *
  { return nullptr; };

  Collector c;
  c.desc = desc;

  clap_preset_discovery_metadata_receiver_t rx{};
  rx.receiver_data = &c;
  rx.on_error = [](const clap_preset_discovery_metadata_receiver_t *, int32_t, const char *) {};
  rx.begin_preset = [](const clap_preset_discovery_metadata_receiver_t *r, const char *name,
                       const char *key) -> bool
  {
    auto *self = static_cast<Collector *>(r->receiver_data);
    self->finish();
    self->open = true;
    self->pending.name = name ? name : "";
    self->pending.loadKey = key ? key : "";
    return true;
  };
  rx.add_plugin_id =
      [](const clap_preset_discovery_metadata_receiver_t *r, const clap_universal_plugin_id_t *id)
  {
    auto *self = static_cast<Collector *>(r->receiver_data);
    if (self->open && id && id->abi && id->id && !std::strcmp(id->abi, "clap") &&
        !std::strcmp(id->id, self->desc->id))
      self->forUs = true;
  };
  rx.set_soundpack_id = [](const clap_preset_discovery_metadata_receiver_t *, const char *) {};
  rx.set_flags = [](const clap_preset_discovery_metadata_receiver_t *, uint32_t) {};
  rx.add_creator = [](const clap_preset_discovery_metadata_receiver_t *, const char *) {};
  rx.set_description = [](const clap_preset_discovery_metadata_receiver_t *, const char *) {};
  rx.set_timestamps = [](const clap_preset_discovery_metadata_receiver_t *, clap_timestamp,
                         clap_timestamp) {};
  rx.add_feature = [](const clap_preset_discovery_metadata_receiver_t *r, const char *f)
  {
    auto *self = static_cast<Collector *>(r->receiver_data);
    if (self->open && f && *f && !self->isDescriptorFeature(f)) self->pending.categories.emplace_back(f);
  };
  rx.add_extra_info = [](const clap_preset_discovery_metadata_receiver_t *, const char *,
                         const char *) {};

  const auto n = factory->count(factory);
  for (uint32_t i = 0; i < n; ++i)
  {
    const auto *pd = factory->get_descriptor(factory, i);
    if (!pd || !pd->id) continue;
    index.pluginLocations = 0;
    const auto *provider = factory->create(factory, &indexer, pd->id);
    if (!provider) continue;
    if (provider->init && provider->init(provider) && provider->get_metadata &&
        index.pluginLocations > 0)
    {
      // a plugin location has no path of its own: one query reads every preset the provider keeps in the plugin
      provider->get_metadata(provider, CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN, nullptr, &rx);
      c.finish();
    }
    if (provider->destroy) provider->destroy(provider);
  }
  return c.entries;
}
}  // namespace Clap::Presets
