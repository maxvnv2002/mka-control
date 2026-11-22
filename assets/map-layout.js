// All coordinates here are screen pixels; geographic site coordinates never move.
function crossesRectangle(a, b, rect) {
  let start = 0, end = 1;
  for (const [value, delta, min, max] of [
    [a.x, b.x - a.x, rect.left, rect.right],
    [a.y, b.y - a.y, rect.top, rect.bottom],
  ]) {
    if (delta === 0) {
      if (value < min || value > max) return false;
    } else {
      const first = (min - value) / delta, last = (max - value) / delta;
      start = Math.max(start, Math.min(first, last));
      end = Math.min(end, Math.max(first, last));
      if (start > end) return false;
    }
  }
  return true;
}

export function chooseSitePlacement(origin, segments, viewport, labels, previous) {
  const spacing = labels.length === 2 ? Math.max(60, (labels[0].width + labels[1].width) / 2 + 12) : 0;
  const halfWidth = spacing / 2 + Math.max(44, ...labels.map(label => label.width)) / 2;
  const labelHeight = Math.max(...labels.map(label => label.height));
  const below = 22 + 12 + labelHeight + 12;
  const side = halfWidth + 16;
  const candidates = [
    {x: 0, y: below}, {x: 0, y: -66},
    {x: -side, y: 0}, {x: side, y: 0},
    {x: -side, y: below}, {x: side, y: below},
    {x: -side, y: -66}, {x: side, y: -66},
  ];
  if (previous) candidates.unshift(previous);
  const placements = candidates.map((offset, rank) => {
    const badges = labels.map((label, index) => {
      const x = offset.x + (index - (labels.length - 1) / 2) * spacing;
      const y = offset.y;
      const cx = origin.x + x, cy = origin.y + y;
      return {x, y, rectangles: [
        {left: cx - 22, right: cx + 22, top: cy - 22, bottom: cy + 22},
        {left: cx - label.width / 2, right: cx + label.width / 2, top: cy - 34 - label.height, bottom: cy - 34},
      ]};
    });
    let overflow = 0, intersections = 0;
    for (const {rectangles} of badges) for (const rect of rectangles) {
      overflow += Math.max(0, 8 - rect.left) + Math.max(0, rect.right - viewport.x + 8) +
        Math.max(0, 8 - rect.top) + Math.max(0, rect.bottom - viewport.y + 8);
      const clearance = {left: rect.left - 6, right: rect.right + 6, top: rect.top - 6, bottom: rect.bottom + 6};
      for (const segment of segments) for (let i = 1; i < segment.length; i++) {
        if (crossesRectangle(segment[i - 1], segment[i], clearance)) intersections++;
      }
    }
    return {offset, badges, overflow, intersections, rank};
  });
  placements.sort((a, b) => a.overflow - b.overflow || a.intersections - b.intersections || a.rank - b.rank);
  return placements[0];
}
