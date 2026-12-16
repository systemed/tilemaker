#include <iostream>
#include <algorithm>
#include <cmath>
#include "external/minunit.h"
#include "geom.h"
#include "visvalingam.h"

static MultiPolygon fromWkt(const char *wkt) {
	MultiPolygon mp;
	geom::read_wkt(wkt, mp);
	geom::correct(mp);
	return mp;
}

static int countPoint(const MultiPolygon &mp, double x, double y) {
	int count = 0;
	geom::for_each_point(mp, [&](const Point &p) { count += p.x() == x && p.y() == y; });
	return count;
}

static bool samePoints(const Ring &a, const Ring &b) {
	return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
		[](const Point &p, const Point &q) { return p.x() == q.x() && p.y() == q.y(); });
}

// Each ring simplified on its own, with nothing done about crossings
static MultiPolygon ringByRing(const MultiPolygon &mp, double distance) {
	MultiPolygon result;
	for (const auto &p : mp) result.push_back(simplifyVis(p, distance));
	return result;
}

// Rings in tile coordinates have the opposite orientation
static MultiPolygon reversed(MultiPolygon mp) {
	for (auto &p : mp) {
		std::reverse(p.outer().begin(), p.outer().end());
		for (auto &ring : p.inners()) std::reverse(ring.begin(), ring.end());
	}
	return mp;
}

// Dropping the vertex at (x, y) makes the rings of mp cross: simplifyVis must keep
// it, whichever way the rings are oriented
static void checkKeeps(const MultiPolygon &mp, double distance, double x, double y, std::size_t polygons) {
	mu_check(geom::is_valid(mp));
	const MultiPolygon crossing = ringByRing(mp, distance);
	mu_check(countPoint(crossing, x, y) < countPoint(mp, x, y));
	mu_check(!geom::is_valid(crossing));

	for (const MultiPolygon &input : { mp, reversed(mp) }) {
		const MultiPolygon result = simplifyVis(input, distance);
		mu_check(geom::is_valid(result));
		mu_check(countPoint(result, x, y) == countPoint(mp, x, y));
		mu_check(result.size() == polygons);
	}
}

MU_TEST(test_polygon_in_a_bay) {
	// The small polygon lies in the bay of the other one that ends at (10 14)
	checkKeeps(fromWkt("MULTIPOLYGON(((0 10,0 20,20 20,20 10,10 14,0 10)),((9 10.5,9 12,11 12,11 10.5,9 10.5)))"),
		3.5, 10, 14, 2);
}

MU_TEST(test_hole_in_a_headland) {
	// As above, but the headland holds a hole of the same polygon
	const MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 10,0 20,20 20,20 10,10 6,0 10),(9 7.5,11 7.5,11 9,9 9,9 7.5)))");
	checkKeeps(mp, 3.5, 10, 6, 1);
	mu_check(simplifyVis(mp, 3.5)[0].inners().size() == 1);
}

MU_TEST(test_polygon_in_a_hole) {
	// A lake on an island in a lake: the hole reaches out to (35 20) around it
	checkKeeps(fromWkt("MULTIPOLYGON(((0 0,0 40,40 40,40 0,0 0),(10 10,30 10,35 20,30 30,10 30,10 10)),"
		"((31 19,31 21,33 20,31 19)))"), 3.6, 35, 20, 2);
}

MU_TEST(test_polygons_touching_at_a_vertex) {
	// The tip of the small polygon touches the end of the bay
	checkKeeps(fromWkt("MULTIPOLYGON(((0 10,0 20,20 20,20 10,10 14,0 10)),((10 14,11 11,9 11,10 14)))"), 3.5, 10, 14, 2);
}

MU_TEST(test_other_rings_unchanged) {
	// Only the ring with an occupied triangle comes out differently: a ring far from
	// the others, with many triangles of the same area, is simplified as on its own
	MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 10,0 20,20 20,20 10,10 14,0 10)),((9 10.5,9 12,11 12,11 10.5,9 10.5)))");
	Polygon coast;
	const int n = 400;
	for (int i = 0; i <= n; i++) {
		const double angle = -2 * M_PI * (i % n) / n, radius = 500 + (i % n * 7) % 5;
		coast.outer().push_back(Point(std::round(5000 + radius * std::cos(angle)), std::round(radius * std::sin(angle))));
	}
	mp.push_back(coast);
	mu_check(geom::is_valid(mp));
	mu_check(!geom::is_valid(ringByRing(mp, 3.5)));

	const MultiPolygon result = simplifyVis(mp, 3.5);
	const Polygon alone = simplifyVis(coast, 3.5);
	mu_check(alone.outer().size() > 10 && alone.outer().size() < coast.outer().size() / 2);
	mu_check(result.size() == 3);
	mu_check(samePoints(result[2].outer(), alone.outer()));
}

MU_TEST(test_valid_result_unchanged) {
	// Nothing crosses after simplifying ring by ring, so that is the result
	const MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 10,0 20,20 20,20 10,10 14,0 10)),((9 0,9 2,11 2,11 0,9 0)))");
	const MultiPolygon expected = ringByRing(mp, 3.5), result = simplifyVis(mp, 3.5);
	mu_check(geom::is_valid(expected) && countPoint(expected, 10, 14) == 0);
	mu_check(result.size() == 2);
	for (std::size_t i = 0; i < 2; i++) mu_check(samePoints(result[i].outer(), expected[i].outer()));
}

MU_TEST_SUITE(test_suite_visvalingam) {
	MU_RUN_TEST(test_polygon_in_a_bay);
	MU_RUN_TEST(test_hole_in_a_headland);
	MU_RUN_TEST(test_polygon_in_a_hole);
	MU_RUN_TEST(test_polygons_touching_at_a_vertex);
	MU_RUN_TEST(test_other_rings_unchanged);
	MU_RUN_TEST(test_valid_result_unchanged);
}

int main() {
	MU_RUN_SUITE(test_suite_visvalingam);
	MU_REPORT();
	return MU_EXIT_CODE;
}
