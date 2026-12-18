#pragma once

#include <math.h>
#include "Zones.h"

struct Offset {
  float east, north;
};

struct LocalFrame {
  Coordinate origin;
  float longitudeScale;

  explicit LocalFrame(Coordinate position)
      : origin(position),
        longitudeScale(0.011132f * cosf(position.latitude * 1.745329252e-9f)) {}

  Offset offset(Coordinate point) const {
    return {
      static_cast<float>(static_cast<int64_t>(point.longitude) - origin.longitude) * longitudeScale,
      static_cast<float>(static_cast<int64_t>(point.latitude) - origin.latitude) * 0.011132f
    };
  }
};

inline bool nearBounds(const Zone &zone, const LocalFrame &frame, float range) {
  const Offset minimum = frame.offset({zone.south, zone.west});
  const Offset maximum = frame.offset({zone.north, zone.east});
  return minimum.east <= range && maximum.east >= -range &&
         minimum.north <= range && maximum.north >= -range;
}

inline float cross(Offset a, Offset b) {
  return a.east * b.north - a.north * b.east;
}

// Return the distance to the first intersection, or infinity for a miss.
inline float entryDistance(const Zone &zone, const LocalFrame &frame, Offset heading, float range) {
  if (!nearBounds(zone, frame, range)) return INFINITY;

  bool inside = false;
  float nearest = INFINITY;
  Offset a = frame.offset(vertices[zone.start + zone.count - 1]);
  for (uint16_t i = 0; i < zone.count; ++i) {
    const Offset b = frame.offset(vertices[zone.start + i]);
    const Offset edge = {b.east - a.east, b.north - a.north};
    if ((a.north > 0) != (b.north > 0) && a.east - a.north * edge.east / edge.north > 0) {
      inside = !inside;
    }
    const float denominator = cross(heading, edge);
    if (fabsf(denominator) > 0.0001f) {
      const float distance = cross(a, edge) / denominator;
      const float alongEdge = cross(a, heading) / denominator;
      if (distance >= 0 && distance <= range && alongEdge >= 0 && alongEdge <= 1) {
        nearest = fminf(nearest, distance);
      }
    }
    a = b;
  }
  return inside ? 0.0f : nearest;
}
