#pragma once

// Host stand-in for upstream's WebServer: no page, no event stream. It keeps the sorting groups
// and each entity's sorting as upstream's does (web_server.h, USE_WEBSERVER_SORTING), in members
// of the same names, which a case reads back.

#include <cstdint>
#include <map>
#include <string>

#include "esphome/core/component.h"
#include "esphome/core/entity_base.h"

namespace esphome::web_server {

struct SortingComponents {
  float weight;
  uint64_t group_id;
};

struct SortingGroup {
  std::string name;
  float weight;
};

class WebServer : public Component {
 public:
  void add_entity_config(EntityBase *entity, float weight, uint64_t group) {
    this->sorting_entitys_[entity] = SortingComponents{weight, group};
  }
  void add_sorting_group(uint64_t group_id, const std::string &group_name, float weight) {
    this->sorting_groups_[group_id] = SortingGroup{group_name, weight};
  }

  std::map<EntityBase *, SortingComponents> sorting_entitys_;
  std::map<uint64_t, SortingGroup> sorting_groups_;
};

}  // namespace esphome::web_server
