/*! \file */ 
#ifndef _VISVALINGAM_H
#define _VISVALINGAM_H

// Visvalingam simplify
Linestring simplifyVis(const Linestring &ls, double max_distance);
Polygon simplifyVis(const Polygon &p, double max_distance);
MultiPolygon simplifyVis(const MultiPolygon &mp, double max_distance);
MultiPolygon simplifyVis(const MultiPolygon &mp, double max_distance, bool &allValid);
// The same as mp = simplifyVis(mp, max_distance, allValid), in place
void simplifyVisInPlace(MultiPolygon &mp, double max_distance, bool &allValid);
// Simplifies all rings together, in place, without letting an edge cross
// another or a ring move across a vertex: a valid multipolygon stays valid
// (exact for integer coordinates).
void simplifyVisTopo(MultiPolygon &mp, double max_distance);
// mp is original with each ring simplified on its own (same polygons and
// rings), and invalid: the groups of polygons that are invalid or clash are
// repaired where the rings cross (see simplifyVisTopo), the rest is kept.
void simplifyVisTopoClusters(MultiPolygon &mp, const MultiPolygon &original, double max_distance);

#endif //_VISVALINGAM_H
