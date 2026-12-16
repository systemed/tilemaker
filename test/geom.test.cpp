#include <iostream>
#include <cmath>
#include "external/minunit.h"
#include "geom.h"

static MultiPolygon fromWkt(const char *wkt) {
	MultiPolygon mp;
	geom::read_wkt(wkt, mp);
	geom::correct(mp);
	return mp;
}

// rect_clip must give a valid result of the expected area
static void checkClip(const char *wkt, const Box &box, std::size_t expectedPolygons, double expectedArea) {
	MultiPolygon mp = fromWkt(wkt);
	mu_check(geom::is_valid(mp));

	MultiPolygon clipped;
	mu_check(rect_clip(mp, box, clipped));
	mu_check(geom::is_valid(clipped));
	mu_check(clipped.size() == expectedPolygons);
	mu_check(std::abs(geom::area(clipped) - expectedArea) < 1e-9);
}

MU_TEST(test_rect_clip_concave) {
	// A U shape whose arms leave the box through its top: Sutherland-Hodgman
	// joins the arms with a zero-width bridge along the box edge
	const char *u = "MULTIPOLYGON(((0 0,0 10,2 10,2 2,8 2,8 10,10 10,10 0,0 0)))";
	checkClip(u, Box(Point(-1, -1), Point(11, 5)), 1, 32);
	// Cutting the base off leaves the two arms as separate polygons
	checkClip(u, Box(Point(-1, 4), Point(11, 12)), 2, 24);
}

MU_TEST(test_rect_clip_holes) {
	const char *holes = "MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0),(1 1,3 1,3 3,1 3,1 1),(6 4,9 4,9 6,6 6,6 4)))";
	// One hole inside the box, one cut by its right edge
	checkClip(holes, Box(Point(-1, -1), Point(7, 7)), 1, 43);
	// Box wholly inside the polygon: the box itself
	checkClip(holes, Box(Point(4, 7), Point(5, 8)), 1, 1);
	// Box wholly inside a hole: nothing
	checkClip(holes, Box(Point(1.5, 1.5), Point(2.5, 2.5)), 0, 0);
}

MU_TEST(test_rect_clip_trivial) {
	const char *square = "MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0)))";
	// Disjoint
	checkClip(square, Box(Point(20, 20), Point(30, 30)), 0, 0);
	// Polygon wholly inside the box is returned as it is
	MultiPolygon mp = fromWkt(square), clipped;
	mu_check(rect_clip(mp, Box(Point(-1, -1), Point(11, 11)), clipped));
	mu_check(geom::equals(mp, clipped));
}

MU_TEST(test_rect_clip_vertex_on_edge) {
	// The ring crosses the box edge at a (duplicated) vertex exactly on it.
	// (Boost's intersection returns nothing for the first box.)
	const char *poly = "MULTIPOLYGON(((0 0,0 4,0 4,0 10,10 10,10 6,12 4,10 2,10 0,0 0)))";
	checkClip(poly, Box(Point(-1, 4), Point(11, 11)), 1, 61.5);
	checkClip(poly, Box(Point(-1, -1), Point(11, 11)), 1, 103);
}

MU_TEST(test_rect_clip_touch_from_inside) {
	// A notch from the top comes down to touch the box's bottom edge at (5 0), then
	// goes back up. The box walk must not run through the touch: two polygons.
	const char *notch = "MULTIPOLYGON(((-5 -5,-5 8,4 8,5 0,6 8,15 8,15 -5,-5 -5)))";
	checkClip(notch, Box(Point(0, 0), Point(10, 10)), 2, 72);
	// The same touching the left edge
	const char *sideNotch = "MULTIPOLYGON(((-5 -5,-5 15,8 15,8 6,0 5,8 4,8 -5,-5 -5)))";
	checkClip(sideNotch, Box(Point(0, 0), Point(10, 10)), 2, 72);
}

// The precheck may only answer true when is_valid does
static void checkPrecheck(const MultiPolygon &mp, bool expected) {
	const bool pre = multiPolygonDefinitelyValid(mp);
	mu_check(pre == expected);
	mu_check(!pre || geom::is_valid(mp));
}

MU_TEST(test_precheck_overlapping_bboxes) {
	// An L and a square in its corner: bboxes overlap, interiors don't
	checkPrecheck(fromWkt("MULTIPOLYGON(((0 0,0 10,2 10,2 2,10 2,10 0,0 0)),((4 4,4 8,8 8,8 4,4 4)))"), true);
	// A polygon inside another's hole
	checkPrecheck(fromWkt("MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0),(2 2,8 2,8 8,2 8,2 2)),((4 4,4 6,6 6,6 4,4 4)))"), true);
	// A polygon inside another's interior
	checkPrecheck(fromWkt("MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0)),((4 4,4 6,6 6,6 4,4 4)))"), false);
	// Crossing polygons
	checkPrecheck(fromWkt("MULTIPOLYGON(((0 0,0 4,4 4,4 0,0 0)),((2 2,2 6,6 6,6 2,2 2)))"), false);
	// Touching at a vertex: valid, but too close to call
	checkPrecheck(fromWkt("MULTIPOLYGON(((0 0,0 10,2 10,2 2,10 2,10 0,0 0)),((2 2,4 8,8 8,8 4,2 2)))"), false);
}

MU_TEST(test_precheck_many_holes) {
	// 400 holes on a grid inside one square
	Polygon p;
	geom::read_wkt("POLYGON((0 0,0 100,100 100,100 0,0 0))", p);
	for (int i = 0; i < 20; i++)
		for (int j = 0; j < 20; j++) {
			Ring hole;
			const double x = 1 + i * 5, y = 1 + j * 5;
			geom::append(hole, Point(x, y)); geom::append(hole, Point(x + 2, y));
			geom::append(hole, Point(x + 2, y + 2)); geom::append(hole, Point(x, y + 2));
			geom::append(hole, Point(x, y));
			p.inners().push_back(hole);
		}
	MultiPolygon mp;
	mp.push_back(p);
	geom::correct(mp);
	checkPrecheck(mp, true);
	// Nest one hole inside another
	Ring nested;
	geom::append(nested, Point(1.5, 1.5)); geom::append(nested, Point(2.5, 1.5));
	geom::append(nested, Point(2.5, 2.5)); geom::append(nested, Point(1.5, 2.5));
	geom::append(nested, Point(1.5, 1.5));
	mp[0].inners().push_back(nested);
	geom::correct(mp);
	checkPrecheck(mp, false);
}

static Ring squareRing(double x, double y, double size) {
	Ring r;
	geom::append(r, Point(x, y)); geom::append(r, Point(x + size, y));
	geom::append(r, Point(x + size, y + size)); geom::append(r, Point(x, y + size));
	geom::append(r, Point(x, y));
	return r;
}

MU_TEST(test_precheck_large_polygon) {
	// A 40000-vertex outer ring (a circle) with 3600 holes: far more than walking the
	// outer ring for every hole would allow (the old 2^26 work cap)
	Polygon p;
	const int n = 40000;
	for (int i = 0; i <= n; i++) {
		const double a = 2 * M_PI * (i % n) / n;
		geom::append(p.outer(), Point(100 + 100 * std::cos(a), 100 + 100 * std::sin(a)));
	}
	for (int i = 0; i < 60; i++)
		for (int j = 0; j < 60; j++)
			p.inners().push_back(squareRing(40 + i * 2, 40 + j * 2, 1));
	MultiPolygon mp;
	mp.push_back(p);
	geom::correct(mp);
	checkPrecheck(mp, true);

	// A hole outside the outer ring
	MultiPolygon outside = mp;
	outside[0].inners().push_back(squareRing(300, 100, 1));
	geom::correct(outside);
	checkPrecheck(outside, false);

	// A hole nested in a hole on the other side of the polygon
	MultiPolygon nested = mp;
	nested[0].inners().insert(nested[0].inners().begin(), squareRing(40.25, 40.25, 0.5));
	geom::correct(nested);
	checkPrecheck(nested, false);
}

static bool sameBox(const Box &a, const Box &b) {
	return geom::equals(a.min_corner(), b.min_corner()) && geom::equals(a.max_corner(), b.max_corner());
}

MU_TEST(test_merge_nearby_boxes) {
	// Far apart (e.g. islands either side of the antimeridian): kept separate
	std::vector<Box> far = merge_nearby_boxes({
		Box(Point(0, 0), Point(10, 10)),
		Box(Point(1000, 0), Point(1010, 10))
	}, 4);
	mu_check(far.size() == 2);

	// Within the gap: merged into their envelope
	std::vector<Box> near = merge_nearby_boxes({
		Box(Point(0, 0), Point(10, 10)),
		Box(Point(13, 0), Point(20, 5))
	}, 4);
	mu_check(near.size() == 1);
	mu_check(sameBox(near[0], Box(Point(0, 0), Point(20, 10))));

	// A and C are only close once B has joined A, after C was passed over
	std::vector<Box> chain = merge_nearby_boxes({
		Box(Point(0, 0), Point(10, 10)),
		Box(Point(30, 0), Point(40, 10)),
		Box(Point(12, 0), Point(27, 10))
	}, 4);
	mu_check(chain.size() == 1);
	mu_check(sameBox(chain[0], Box(Point(0, 0), Point(40, 10))));
}

MU_TEST(test_multipolygon_index_boxes) {
	// One polygon, or outers close together: the envelope
	MultiPolygon one = fromWkt("MULTIPOLYGON(((0 0,0 1,1 1,1 0,0 0)))");
	mu_check(multipolygon_index_boxes(one, 0.05).size() == 1);
	MultiPolygon close = fromWkt("MULTIPOLYGON(((0 0,0 1,1 1,1 0,0 0)),((1.5 0,1.5 1,2.5 1,2.5 0,1.5 0)))");
	std::vector<Box> closeBoxes = multipolygon_index_boxes(close, 0.05);
	mu_check(closeBoxes.size() == 1);
	mu_check(sameBox(closeBoxes[0], Box(Point(0, 0), Point(2.5, 1))));

	// Islands on both sides of the antimeridian: one box each, not one
	// spanning every longitude
	MultiPolygon aleutians = fromWkt("MULTIPOLYGON(((-179.5 52,-179.5 52.5,-179 52.5,-179 52,-179.5 52)),"
	                                 "((179 52,179 52.5,179.5 52.5,179.5 52,179 52)))");
	std::vector<Box> boxes = multipolygon_index_boxes(aleutians, 0.05);
	mu_check(boxes.size() == 2);
	for (const Box &b : boxes)
		mu_check(b.max_corner().x() - b.min_corner().x() < 1);
}

MU_TEST(test_simplify_no_holes) {
	// A near-collinear vertex goes; the corners, on the envelope, stay
	MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 0,0 100,100 100,100 0,50 1,0 0)))");
	Polygon p = simplify(mp[0], 5);
	mu_check(p.outer().size() == 5);
	mu_check(p.inners().empty());
	mu_check(geom::is_valid(p));
}

MU_TEST(test_simplify_hole_near_outer) {
	// The outer ring has a spike up to (50 8). Dropping the hole's vertex at
	// (50 12) would take the hole's edge to y=5, across the spike, so the
	// hole must be checked against the outer ring and keep that vertex.
	MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 0,0 100,100 100,100 0,55 0,50 8,45 0,0 0),(30 5,50 12,70 5,50 20,30 5)))");
	mu_check(geom::is_valid(mp));
	Polygon p = simplify(mp[0], 8);
	mu_check(p.inners().size() == 1);
	mu_check(p.inners()[0].size() == 5);
	mu_check(geom::is_valid(p));
}

// Within a RingPointIndexScope, point-in-ring tests answer from the ring's cached box
// or from the index (ring_point_index.h). They must give the answers of the walk over
// the whole ring: inside, on the boundary and outside, near the box and far from it.
static MultiPolygon starPolygon(double cx, double cy, double radius, int points) {
	std::string wkt = "MULTIPOLYGON(((";
	for (int i = 0; i <= points; i++) {
		const double a = 2 * M_PI * (i % points) / points;
		const double r = radius * (i % 2 ? 0.6 : 1.0);
		if (i) wkt += ",";
		wkt += std::to_string(cx + r * std::cos(a)) + " " + std::to_string(cy + r * std::sin(a));
	}
	wkt += ")))";
	return fromWkt(wkt.c_str());
}

static int pointInRingAnswer(Point const &p, Ring const &r) {
	return boost::geometry::within(p, r) ? 1 : boost::geometry::covered_by(p, r) ? 0 : -1;
}

MU_TEST(test_ring_point_index_scope) {
	// 2000 points (indexed and boxed) and 40 points (boxed only)
	for (int n : { 2000, 40 }) {
		const MultiPolygon mp = starPolygon(10, 50, 3, n);
		mu_check(mp.size() == 1);
		const Ring &ring = mp[0].outer();

		std::vector<Point> points;
		for (std::size_t i = 0; i + 1 < ring.size(); i++) {
			points.push_back(ring[i]);
			points.push_back(Point((ring[i].x() + ring[i + 1].x()) / 2, (ring[i].y() + ring[i + 1].y()) / 2));
		}
		for (int i = -10; i <= 10; i++)
			for (int j = -10; j <= 10; j++)
				points.push_back(Point(10 + i * 0.4, 50 + j * 0.4));
		Box box;
		boost::geometry::envelope(ring, box);
		for (double d : { 1e-12, 1e-6, 1.0 }) {
			points.push_back(Point(box.min_corner().x() - d, 50));
			points.push_back(Point(box.max_corner().x() + d, 50));
			points.push_back(Point(10, box.min_corner().y() - d));
			points.push_back(Point(10, box.max_corner().y() + d));
		}

		std::vector<int> walked;
		for (auto const &p : points) walked.push_back(pointInRingAnswer(p, ring));
		int differences = 0, inside = 0, outside = 0, boundary = 0;
		{
			RingPointIndexScope pointIndex;
			for (std::size_t i = 0; i < points.size(); i++) {
				const int answer = pointInRingAnswer(points[i], ring);
				if (answer != walked[i]) differences++;
				(answer > 0 ? inside : answer < 0 ? outside : boundary)++;
			}
		}
		mu_check(differences == 0);
		mu_check(inside > 0 && outside > 0 && boundary > 0);
	}
}

static double holeArea(const MultiPolygon &mp) {
	double area = 0;
	for (const auto &p : mp)
		for (const auto &ring : p.inners()) area += std::abs(geom::area(ring));
	return area;
}

// Reads without correcting the orientation: these are in tile coordinates
static MultiPolygon fromTileWkt(const char *wkt) {
	MultiPolygon mp;
	geom::read_wkt(wkt, mp);
	return mp;
}

MU_TEST(test_repair_keeps_holes) {
	// Simplified polygons from real tiles, with holes that cross the outer ring. Cutting out
	// all holes at once returns nothing with Boost 1.83, and a zero-width buffer fills them.
	MultiPolygon lake = fromTileWkt("MULTIPOLYGON(((2191 1773,2217 1810,2211 1886,2237 1921,2204 1899,2205 1818,2191 1773),"
		"(2194 1775,2205 1813,2206 1799,2194 1775),(2208 1818,2204 1847,2210 1843,2208 1818),(2210 1869,2208 1894,2211 1886,2210 1869)))");
	mu_check(!geom::is_valid(lake));
	mu_check(repair_multi_polygon(lake));
	mu_check(geom::is_valid(lake));
	mu_check(std::abs(geom::area(lake) - 1126.7) < 1 && std::abs(holeArea(lake) - 29.5) < 1);

	MultiPolygon river = fromTileWkt("MULTIPOLYGON(((4116 1135,4080 1157,4054 1203,4055 1234,4031 1300,3989 1303,3970 1280,4012 1275,"
		"4022 1259,4010 1212,4048 1156,4054 1203,4080 1157,4116 1135),(4020 1200,4011 1212,4024 1248,4032 1214,4020 1200),"
		"(4038 1176,4026 1194,4034 1234,4014 1290,4028 1282,4052 1219,4038 1176),(4034 1280,4018 1299,4031 1300,4034 1280),"
		"(4005 1292,4010 1276,3973 1275,4005 1292)))");
	mu_check(!geom::is_valid(river));
	mu_check(repair_multi_polygon(river));
	mu_check(geom::is_valid(river));
	mu_check(std::abs(geom::area(river) - 2454.9) < 1 && std::abs(holeArea(river) - 2126.9) < 1);
}

MU_TEST(test_repair_never_covers_holes) {
	// The outer ring is a sliver next to its holes, which a zero-width buffer would cover.
	// It depends on the Boost version if another repair works. If not, the polygon is kept
	const MultiPolygon mp = fromTileWkt("MULTIPOLYGON(((2075 3273,2075 3327,2073 3323,2075 3273),(2070 3305,2073 3324,2075 3321,2070 3305),"
		"(2029 3372,2026 3375,2030 3383,2029 3372),(2033 3366,2028 3396,2037 3375,2033 3366),(2025 3395,2026 3391,2017 3390,2025 3395),"
		"(2035 3367,2038 3371,2043 3361,2035 3367),(2038 3361,2049 3352,2045 3352,2038 3361),(2057 3347,2062 3342,2065 3338,2057 3347)))");
	MultiPolygon repaired = mp;
	if (repair_multi_polygon(repaired)) {
		mu_check(geom::is_valid(repaired));
		mu_check(geom::area(repaired) <= std::abs(geom::area(mp[0].outer())));
	} else {
		mu_check(repaired.size() == 1 && geom::num_points(repaired) == geom::num_points(mp));
	}
}

// The coordinates as the writer puts them into the tile
static MultiPolygon truncated(MultiPolygon mp) {
	geom::for_each_point(mp, [](Point &p) { p = Point(int(p.x()), int(p.y())); });
	return mp;
}

static void checkRounds(const char *wkt, std::size_t polygons) {
	const MultiPolygon mp = fromWkt(wkt);
	mu_check(geom::is_valid(mp));
	mu_check(!geom::is_valid(truncated(mp)));

	MultiPolygon rounded = mp;
	mu_check(round_to_grid(rounded));
	mu_check(geom::equals(rounded, truncated(rounded)));
	mu_check(geom::is_valid(rounded));
	mu_check(rounded.size() == polygons);
	mu_check(std::abs(geom::area(rounded) - geom::area(mp)) < geom::perimeter(mp) / 2);
}

MU_TEST(test_round_to_grid) {
	// Repaired polygons whose new points lie between grid points. Rounding is enough here:
	checkRounds("MULTIPOLYGON(((793.7777777777778 2486.3333333333335,798 2485,788 2478,779 2491,"
		"789.5197740112994 2487.677966101695,789 2483,794 2486,793.7777777777778 2486.3333333333335)))", 1);
	// Here the rounded ring touches itself, which takes a repair:
	checkRounds("MULTIPOLYGON(((2967.7017543859647 3481,2967 3441,2895 3446,2898 3616,2970 3612,"
		"2967.7068965517242 3481.2931034482758,2965 3484,2965 3481,2967.7017543859647 3481)))", 1);
}

MU_TEST(test_round_to_grid_keeps_integers) {
	// Integer coordinates are left alone, also if they are invalid
	const MultiPolygon mp = fromWkt("MULTIPOLYGON(((0 0,10 10,10 0,0 10,0 0)),((20 0,20 5,25 5,20 0)))");
	MultiPolygon rounded = mp;
	mu_check(round_to_grid(rounded));
	mu_check(rounded.size() == 2 && rounded[0].outer().size() == 5);
	for (std::size_t i = 0; i < 5; i++) mu_check(geom::equals(rounded[0].outer()[i], mp[0].outer()[i]));
}

MU_TEST(test_round_to_grid_keeps_islands) {
	// Rounded, the outline of the hole crosses itself. If the repair gives up the hole,
	// the result must not be used
	const MultiPolygon mp = fromWkt("MULTIPOLYGON(((1024 2498,1024 2047,-1 2047,-1 2498,1024 2498),"
		"("
		"622.85714285714289 2117.7142857142858,622 2116,620 2116,619 2114,621 2114,621 2111,623 2112,"
		"620 2110,622 2110,620 2108,623 2108,627 2106,625 2104,624 2106,621 2106,620 2103,625 2099,"
		"627 2099,627 2102,626 2103,630 2103,631 2101,628 2101,628 2099,629 2097,627 2098,625 2097,"
		"628 2091,635 2096,637 2101,635 2111,632 2116,632 2118,634 2115,634 2119,629 2128,626 2130,"
		"623 2128,624 2123,625 2122,623 2120,624 2120,624 2118,622.85714285714289 2117.7142857142858),"
		"(622.66666666666663 2117.6666666666665,620 2117,621 2116,622.66666666666663 2117.6666666666665"
		")))");
	MultiPolygon rounded = mp;
	round_to_grid(rounded);
	double holes = 0, expected = 0;
	for (const auto &p : rounded) for (const auto &ring : p.inners()) holes += std::abs(geom::area(ring));
	for (const auto &ring : mp[0].inners()) expected += std::abs(geom::area(ring));
	mu_check(expected > 300);
	mu_check(std::abs(holes - expected) < 60);
}

MU_TEST_SUITE(test_suite_geom) {
	MU_RUN_TEST(test_repair_keeps_holes);
	MU_RUN_TEST(test_repair_never_covers_holes);
	MU_RUN_TEST(test_round_to_grid);
	MU_RUN_TEST(test_round_to_grid_keeps_integers);
	MU_RUN_TEST(test_round_to_grid_keeps_islands);
	MU_RUN_TEST(test_ring_point_index_scope);
	MU_RUN_TEST(test_rect_clip_concave);
	MU_RUN_TEST(test_rect_clip_holes);
	MU_RUN_TEST(test_rect_clip_trivial);
	MU_RUN_TEST(test_rect_clip_vertex_on_edge);
	MU_RUN_TEST(test_rect_clip_touch_from_inside);
	MU_RUN_TEST(test_precheck_overlapping_bboxes);
	MU_RUN_TEST(test_precheck_many_holes);
	MU_RUN_TEST(test_precheck_large_polygon);
	MU_RUN_TEST(test_merge_nearby_boxes);
	MU_RUN_TEST(test_multipolygon_index_boxes);
	MU_RUN_TEST(test_simplify_no_holes);
	MU_RUN_TEST(test_simplify_hole_near_outer);
}

int main() {
	MU_RUN_SUITE(test_suite_geom);
	MU_REPORT();
	return MU_EXIT_CODE;
}
