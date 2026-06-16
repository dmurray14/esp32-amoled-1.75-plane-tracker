#include <unity.h>
#include <math.h>
#include "geo.h"

void setUp(void) {}
void tearDown(void) {}

void test_haversine_known(void) {
    // ~0.5 deg of latitude ~= 55.6 km
    float d = haversine_km(39.0f, -75.0f, 39.5f, -75.0f);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 55.6f, d);
}
void test_bearing_north(void) {
    float b = bearing_deg(39.0f, -75.0f, 40.0f, -75.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 0.0f, b);
}
void test_bearing_east(void) {
    float b = bearing_deg(0.0f, 0.0f, 0.0f, 1.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 90.0f, b);
}
void test_km_to_nm(void) {
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 1.0f, km_to_nm(1.852f));
}
void test_project_straight_up(void) {
    // bearing == heading, half range -> straight up from centre
    ScreenPoint p = radar_project(0, 1.0f, 2.0f, 0, 100, 100, 80);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 100.0f, p.x);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 60.0f, p.y);   // up = smaller y
    TEST_ASSERT_TRUE(p.in_range);
}
void test_project_right_with_heading(void) {
    // target due north, but device faces west (heading 270) -> target to the right
    ScreenPoint p = radar_project(0, 2.0f, 2.0f, 270, 100, 100, 80);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 180.0f, p.x);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 100.0f, p.y);
}
void test_project_out_of_range(void) {
    ScreenPoint p = radar_project(0, 5.0f, 2.0f, 0, 100, 100, 80);
    TEST_ASSERT_FALSE(p.in_range);
}

int main(int, char **) {
    UNITY_BEGIN();
    RUN_TEST(test_haversine_known);
    RUN_TEST(test_bearing_north);
    RUN_TEST(test_bearing_east);
    RUN_TEST(test_km_to_nm);
    RUN_TEST(test_project_straight_up);
    RUN_TEST(test_project_right_with_heading);
    RUN_TEST(test_project_out_of_range);
    return UNITY_END();
}
