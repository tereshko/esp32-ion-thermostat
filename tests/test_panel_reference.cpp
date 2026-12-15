#include "framework.h"
#include "../panel-fw/src/panel_reference.h"
#include <cstring>

using namespace panel_reference;

TEST(panel_home_averages_two_live_rooms_with_no_wall) {
  Readings readings;
  readings.rooms[0] = 20;
  readings.rooms[1] = 24;
  readings.names[0] = "Nursery";
  readings.names[1] = "Bedroom";
  CHECK_EQ(readings.average().count, 2);
  CHECK_EQ(readings.display(kAverage).temperature, 22);
  CHECK_EQ(readings.display(kWall).temperature, 22); // Older saved wall selection.
  CHECK_EQ(readings.display(kWall).source, kAverage);
  CHECK(readings.display(kAverage).room_name[0] == '\0');
}

TEST(panel_home_uses_the_selected_room_and_keeps_the_name_while_stale) {
  Readings readings;
  readings.wall = 22;
  readings.rooms[0] = 20;
  readings.names[0] = "Nursery";
  readings.rooms[7] = 26;
  readings.names[7] = "Office";
  const int source = room_source(7);
  CHECK_EQ(readings.display(source).temperature, 26);
  CHECK(std::strcmp(readings.display(source).room_name, "Office") == 0);
  readings.rooms[7] = NAN;
  CHECK(isnan(readings.display(source).temperature));
  CHECK(std::strcmp(readings.display(source).room_name, "Office") == 0);
  CHECK_EQ(readings.display(kAverage).temperature, 21);
  readings.names[7] = nullptr;
  CHECK_EQ(readings.display(source).source, kAverage);
  CHECK_EQ(readings.display(kWall).temperature, 22);
}

TEST(panel_home_shows_no_temperature_when_all_readings_are_missing) {
  Readings readings;
  readings.names[0] = "Nursery";
  CHECK_EQ(readings.average().count, 0);
  CHECK(isnan(readings.display(kAverage).temperature));
  CHECK(isnan(readings.display(kWall).temperature));
}
