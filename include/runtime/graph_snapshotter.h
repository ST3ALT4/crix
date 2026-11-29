#ifndef GRAPH_SNAPSHOTTER_H
#define GRAPH_SNAPSHOTTER_H

#include "common/track_spec.h"
#include "common/graph_snapshot.h"
#include <dap/session.h>
#include <vector>
#include <cstdint>

class GraphSnapshotter {
public:
  // Captures dynamic snapshots for all configured structures in track_spec.
  static std::vector<GraphSnapshot> capture(
      dap::Session *session,
      int64_t frame_id,
      const TrackSpec &spec,
      const std::vector<GraphSnapshot> &prev_snaps = {});
};

#endif // GRAPH_SNAPSHOTTER_H
