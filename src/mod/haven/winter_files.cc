#include "haven/winter_files.h"

// #embed is C23. Clang, the project's only compiler, takes it in C++ as an extension.
#pragma clang diagnostic ignored "-Wc23-extensions"

namespace
{
constexpr uint8_t gatePreview[] = {
#embed "../../../assets/haven_seasons/gate_preview.png"
};
// clang-format off
constexpr uint8_t kChristmasTreeDds[] = {
#embed "../../../assets/haven_winter/christmas_tree.dds"
};
constexpr uint8_t kChristmasTree1Mesh[] = {
#embed "../../../assets/haven_winter/christmas_tree_1.mesh"
};
constexpr uint8_t kChristmasTree2Mesh[] = {
#embed "../../../assets/haven_winter/christmas_tree_2.mesh"
};
constexpr uint8_t kChristmasTree3Mesh[] = {
#embed "../../../assets/haven_winter/christmas_tree_3.mesh"
};
constexpr uint8_t kChristmasTree4Mesh[] = {
#embed "../../../assets/haven_winter/christmas_tree_4.mesh"
};
constexpr uint8_t kChristmasTreeMsaeDds[] = {
#embed "../../../assets/haven_winter/christmas_tree_msae.dds"
};
constexpr uint8_t kFir1Mesh[] = {
#embed "../../../assets/haven_winter/fir_1.mesh"
};
constexpr uint8_t kFir2Mesh[] = {
#embed "../../../assets/haven_winter/fir_2.mesh"
};
constexpr uint8_t kFir3Mesh[] = {
#embed "../../../assets/haven_winter/fir_3.mesh"
};
constexpr uint8_t kFlatNormalDds[] = {
#embed "../../../assets/haven_winter/flat_normal.dds"
};
constexpr uint8_t kIceDds[] = {
#embed "../../../assets/haven_winter/ice.dds"
};
constexpr uint8_t kSnowCloudDds[] = {
#embed "../../../assets/haven_winter/snow_cloud.dds"
};
constexpr uint8_t kSnowGroundDds[] = {
#embed "../../../assets/haven_winter/snow_ground.dds"
};
constexpr uint8_t kSnowfallDds[] = {
#embed "../../../assets/haven_winter/snowfall.dds"
};
constexpr uint8_t kSnowstormDds[] = {
#embed "../../../assets/haven_winter/snowstorm.dds"
};
constexpr uint8_t season0[] = {
#embed "../../../assets/haven_seasons/fall.png"
};
constexpr uint8_t season1[] = {
#embed "../../../assets/haven_seasons/spring.png"
};
constexpr uint8_t season2[] = {
#embed "../../../assets/haven_seasons/summer.png"
};
constexpr uint8_t season3[] = {
#embed "../../../assets/haven_seasons/ocean.png"
};
constexpr uint8_t season4[] = {
#embed "../../../assets/haven_seasons/fallair.png"
};
constexpr uint8_t season5[] = {
#embed "../../../assets/haven_seasons/springair.png"
};
constexpr uint8_t season6[] = {
#embed "../../../assets/haven_seasons/palette.png"
};
constexpr uint8_t season7[] = {
#embed "../../../assets/haven_seasons/maple.mesh"
};
constexpr uint8_t season8[] = {
#embed "../../../assets/haven_seasons/sakura.mesh"
};
constexpr uint8_t season9[] = {
#embed "../../../assets/haven_seasons/blossom.mesh"
};
constexpr uint8_t season10[] = {
#embed "../../../assets/haven_seasons/green.mesh"
};
constexpr uint8_t season11[] = {
#embed "../../../assets/haven_seasons/pumpkin.mesh"
};
constexpr uint8_t season12[] = {
#embed "../../../assets/haven_seasons/pool.mesh"
};
constexpr uint8_t season13[] = {
#embed "../../../assets/haven_seasons/litter.mesh"
};
constexpr uint8_t season14[] = {
#embed "../../../assets/haven_seasons/spire.mesh"
};
constexpr uint8_t season15[] = {
#embed "../../../assets/haven_seasons/portal.mesh"
};
constexpr uint8_t ocean0[] = {
#embed "../../../assets/haven_seasons/deck.png"
};
constexpr uint8_t ocean1[] = {
#embed "../../../assets/haven_seasons/alloy.png"
};
constexpr uint8_t ocean2[] = {
#embed "../../../assets/haven_seasons/horizon.png"
};
constexpr uint8_t ocean3[] = {
#embed "../../../assets/haven_seasons/housing.mesh"
};
constexpr uint8_t ocean4[] = {
#embed "../../../assets/haven_seasons/rotor.mesh"
};
constexpr uint8_t ocean5[] = {
#embed "../../../assets/haven_seasons/lock.mesh"
};
constexpr uint8_t ocean6[] = {
#embed "../../../assets/haven_seasons/surface.mesh"
};
constexpr uint8_t ocean7[] = {
#embed "../../../assets/haven_seasons/surge.mesh"
};
constexpr uint8_t ocean8[] = {
#embed "../../../assets/haven_seasons/piers.mesh"
};
constexpr uint8_t flora0[] = {
#embed "../../../assets/haven_seasons/palm.mesh"
};
constexpr uint8_t flora1[] = {
#embed "../../../assets/haven_seasons/petalbed.mesh"
};
constexpr uint8_t flora2[] = {
#embed "../../../assets/haven_seasons/autumnbed.mesh"
};
constexpr uint8_t flora3[] = {
#embed "../../../assets/haven_seasons/tropicalbed.mesh"
};
// clang-format on

constexpr HavenWinterFile kHavenWinterFiles[] = {
    {"christmas_tree.dds", kChristmasTreeDds},
    {"christmas_tree_1.mesh", kChristmasTree1Mesh},
    {"christmas_tree_2.mesh", kChristmasTree2Mesh},
    {"christmas_tree_3.mesh", kChristmasTree3Mesh},
    {"christmas_tree_4.mesh", kChristmasTree4Mesh},
    {"christmas_tree_msae.dds", kChristmasTreeMsaeDds},
    {"fir_1.mesh", kFir1Mesh},
    {"fir_2.mesh", kFir2Mesh},
    {"fir_3.mesh", kFir3Mesh},
    {"flat_normal.dds", kFlatNormalDds},
    {"fall.png", season0},
    {"spring.png", season1},
    {"summer.png", season2},
    {"ocean.png", season3},
    {"fallair.png", season4},
    {"springair.png", season5},
    {"palette.png", season6},
    {"maple.mesh", season7},
    {"sakura.mesh", season8},
    {"blossom.mesh", season9},
    {"green.mesh", season10},
    {"pumpkin.mesh", season11},
    {"pool.mesh", season12},
    {"litter.mesh", season13},
    {"spire.mesh", season14},
    {"portal.mesh", season15},
    {"deck.png", ocean0},
    {"alloy.png", ocean1},
    {"horizon.png", ocean2},
    {"housing.mesh", ocean3},
    {"gate_preview.png", gatePreview},
    {"rotor.mesh", ocean4},
    {"lock.mesh", ocean5},
    {"surface.mesh", ocean6},
    {"surge.mesh", ocean7},
    {"piers.mesh", ocean8},
    {"palm.mesh", flora0},
    {"petalbed.mesh", flora1},
    {"autumnbed.mesh", flora2},
    {"tropicalbed.mesh", flora3},
    {"ice.dds", kIceDds},
    {"snow_cloud.dds", kSnowCloudDds},
    {"snow_ground.dds", kSnowGroundDds},
    {"snowfall.dds", kSnowfallDds},
    {"snowstorm.dds", kSnowstormDds},
};
} // namespace

std::span<const HavenWinterFile> HavenWinterFiles()
{ return kHavenWinterFiles; }
