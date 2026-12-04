// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: scalar_tests.cpp
// Brief: ember::math scalar functions: golden values, identities over dense sweeps, the EE edge
//        semantics both platforms share, and (PC only) a sweep against the platform's libm.
//
// The golden values are the correctly rounded float of the exact result, computed once in double
// precision from the float input. They are bit patterns, not decimal literals: the EE compiler
// rounds literals toward zero, so 0.1f is a different float there. Each table test logs its worst
// error, which is how docs/architecture/core.md §5's accuracy table is filled in (PC, PCSX2 and,
// at a milestone gate, hardware).
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using math_tests::Random;

namespace
{

struct Golden
{
    u32 input;
    u32 expected;
};

struct Golden2
{
    u32 x;
    u32 y;
    u32 expected;
};

// clang-format off
constexpr Golden kSin[] = {
    { 0x00000000u, 0x00000000u }, // sin(0) = 0
    { 0x38D1B717u, 0x38D1B717u }, // sin(9.99999975e-05) = 9.99999975e-05
    { 0x3A83126Fu, 0x3A83126Eu }, // sin(0.00100000005) = 0.000999999931
    { 0x3DCCCCCDu, 0x3DCC7577u }, // sin(0.100000001) = 0.0998334214
    { 0x3E800000u, 0x3E7D5777u }, // sin(0.25) = 0.247403964
    { 0x3F000000u, 0x3EF57744u }, // sin(0.5) = 0.47942555
    { 0x3F490FDBu, 0x3F3504F3u }, // sin(0.785398185) = 0.707106769
    { 0x3F800000u, 0x3F576AA4u }, // sin(1) = 0.841470957
    { 0x3F99999Au, 0x3F6E9A1Du }, // sin(1.20000005) = 0.932039082
    { 0x3FC90FDBu, 0x3F800000u }, // sin(1.57079637) = 1
    { 0x40000000u, 0x3F68C7B7u }, // sin(2) = 0.909297407
    { 0x40200000u, 0x3F193578u }, // sin(2.5) = 0.598472118
    { 0x40400000u, 0x3E1081C3u }, // sin(3) = 0.141120002
    { 0x40490FDBu, 0xB3BBBD2Eu }, // sin(3.14159274) = -8.74227766e-08
    { 0x40600000u, 0xBEB399DCu }, // sin(3.5) = -0.350783229
    { 0x40800000u, 0xBF41BDCFu }, // sin(4) = -0.756802499
    { 0x4096CBE4u, 0xBF800000u }, // sin(4.71238899) = -1
    { 0x40A00000u, 0xBF757C10u }, // sin(5) = -0.958924294
    { 0x40C00000u, 0xBE8F0F8Cu }, // sin(6) = -0.279415488
    { 0x40C90FDBu, 0x343BBD2Eu }, // sin(6.28318548) = 1.74845553e-07
    { 0x40F00000u, 0x3F7020C4u }, // sin(7.5) = 0.937999964
    { 0x41200000u, 0xBF0B44F8u }, // sin(10) = -0.54402113
    { 0x41C80000u, 0xBE078738u }, // sin(25) = -0.132351756
    { 0x42C80000u, 0xBF01A12Eu }, // sin(100) = -0.506365657
    { 0x447A0000u, 0x3F53AE61u }, // sin(1000) = 0.826879561
    { 0xBE99999Au, 0xBE974E6Du }, // sin(-0.300000012) = -0.295520216
    { 0xBF800000u, 0xBF576AA4u }, // sin(-1) = -0.841470957
    { 0xC0000000u, 0xBF68C7B7u }, // sin(-2) = -0.909297407
    { 0xC0490FDBu, 0x33BBBD2Eu }, // sin(-3.14159274) = 8.74227766e-08
    { 0xC0A00000u, 0x3F757C10u }, // sin(-5) = 0.958924294
    { 0xC2C80000u, 0x3F01A12Eu }, // sin(-100) = 0.506365657
};

constexpr Golden kCos[] = {
    { 0x00000000u, 0x3F800000u }, // cos(0) = 1
    { 0x38D1B717u, 0x3F800000u }, // cos(9.99999975e-05) = 1
    { 0x3A83126Fu, 0x3F7FFFF8u }, // cos(0.00100000005) = 0.999999523
    { 0x3DCCCCCDu, 0x3F7EB898u }, // cos(0.100000001) = 0.995004177
    { 0x3E800000u, 0x3F780AA5u }, // cos(0.25) = 0.968912423
    { 0x3F000000u, 0x3F60A940u }, // cos(0.5) = 0.87758255
    { 0x3F490FDBu, 0x3F3504F3u }, // cos(0.785398185) = 0.707106769
    { 0x3F800000u, 0x3F0A5140u }, // cos(1) = 0.540302277
    { 0x3F99999Au, 0x3EB986F3u }, // cos(1.20000005) = 0.362357706
    { 0x3FC90FDBu, 0xB33BBD2Eu }, // cos(1.57079637) = -4.37113883e-08
    { 0x40000000u, 0xBED51133u }, // cos(2) = -0.416146845
    { 0x40200000u, 0xBF4D17BFu }, // cos(2.5) = -0.801143587
    { 0x40400000u, 0xBF7D7026u }, // cos(3) = -0.989992499
    { 0x40490FDBu, 0xBF800000u }, // cos(3.14159274) = -1
    { 0x40600000u, 0xBF6FBBA0u }, // cos(3.5) = -0.93645668
    { 0x40800000u, 0xBF275530u }, // cos(4) = -0.653643608
    { 0x4096CBE4u, 0x324CDE2Eu }, // cos(4.71238899) = 1.19248806e-08
    { 0x40A00000u, 0x3E913C2Cu }, // cos(5) = 0.2836622
    { 0x40C00000u, 0x3F75CDB8u }, // cos(6) = 0.960170269
    { 0x40C90FDBu, 0x3F800000u }, // cos(6.28318548) = 1
    { 0x40F00000u, 0x3EB17A2Fu }, // cos(7.5) = 0.346635312
    { 0x41200000u, 0xBF56CD64u }, // cos(10) = -0.839071512
    { 0x41C80000u, 0x3F7DBF78u }, // cos(25) = 0.991202831
    { 0x42C80000u, 0x3F5CC0EEu }, // cos(100) = 0.862318873
    { 0x447A0000u, 0x3F0FF813u }, // cos(1000) = 0.562379062
    { 0xBE99999Au, 0x3F7490EFu }, // cos(-0.300000012) = 0.955336511
    { 0xBF800000u, 0x3F0A5140u }, // cos(-1) = 0.540302277
    { 0xC0000000u, 0xBED51133u }, // cos(-2) = -0.416146845
    { 0xC0490FDBu, 0xBF800000u }, // cos(-3.14159274) = -1
    { 0xC0A00000u, 0x3E913C2Cu }, // cos(-5) = 0.2836622
    { 0xC2C80000u, 0x3F5CC0EEu }, // cos(-100) = 0.862318873
};

constexpr Golden kTan[] = {
    { 0x00000000u, 0x00000000u }, // tan(0) = 0
    { 0x3A83126Fu, 0x3A831272u }, // tan(0.00100000005) = 0.0010000004
    { 0x3DCCCCCDu, 0x3DCD7C44u }, // tan(0.100000001) = 0.100334674
    { 0x3F000000u, 0x3F0BDA7Bu }, // tan(0.5) = 0.546302497
    { 0x3F490FDBu, 0x3F800000u }, // tan(0.785398185) = 1
    { 0x3F800000u, 0x3FC75923u }, // tan(1) = 1.55740774
    { 0x3F99999Au, 0x40249E23u }, // tan(1.20000005) = 2.5721519
    { 0x3FC00000u, 0x41619F6Bu }, // tan(1.5) = 14.1014204
    { 0x40000000u, 0xC00BD7B1u }, // tan(2) = -2.18503976
    { 0x40200000u, 0xBF3F3CDAu }, // tan(2.5) = -0.747022271
    { 0x40400000u, 0xBE11F7B9u }, // tan(3) = -0.142546549
    { 0x40490FDBu, 0x33BBBD2Eu }, // tan(3.14159274) = 8.74227766e-08
    { 0x40800000u, 0x3F94337Du }, // tan(4) = 1.1578213
    { 0x40A00000u, 0xC0585A5Cu }, // tan(5) = -3.3805151
    { 0xBF000000u, 0xBF0BDA7Bu }, // tan(-0.5) = -0.546302497
    { 0xBF800000u, 0xBFC75923u }, // tan(-1) = -1.55740774
    { 0xBFC00000u, 0xC1619F6Bu }, // tan(-1.5) = -14.1014204
    { 0xC0400000u, 0x3E11F7B9u }, // tan(-3) = 0.142546549
    { 0x41200000u, 0x3F25FAFAu }, // tan(10) = 0.648360848
    { 0x42C80000u, 0xBF1653A7u }, // tan(100) = -0.587213933
};

constexpr Golden kAtan[] = {
    { 0x00000000u, 0x00000000u }, // atan(0) = 0
    { 0x38D1B717u, 0x38D1B717u }, // atan(9.99999975e-05) = 9.99999975e-05
    { 0x3DCCCCCDu, 0x3DCC1F14u }, // atan(0.100000001) = 0.0996686518
    { 0x3E99999Au, 0x3E9539D4u }, // atan(0.300000012) = 0.291456819
    { 0x3ED413CDu, 0x3EC90FDBu }, // atan(0.414213568) = 0.392699093
    { 0x3F000000u, 0x3EED6338u }, // atan(0.5) = 0.463647604
    { 0x3F400000u, 0x3F24BC7Du }, // atan(0.75) = 0.643501103
    { 0x3F800000u, 0x3F490FDBu }, // atan(1) = 0.785398185
    { 0x3FC00000u, 0x3F7B985Fu }, // atan(1.5) = 0.982793748
    { 0x40000000u, 0x3F8DB70Du }, // atan(2) = 1.10714877
    { 0x401A827Au, 0x3F96CBE4u }, // atan(2.41421366) = 1.17809725
    { 0x40400000u, 0x3F9FE0BBu }, // atan(3) = 1.24904573
    { 0x41200000u, 0x3FBC4DE9u }, // atan(10) = 1.47112763
    { 0x42C80000u, 0x3FC7C82Fu }, // atan(100) = 1.56079662
    { 0x461C4000u, 0x3FC90C94u }, // atan(10000) = 1.57069635
    { 0x4CBEBC20u, 0x3FC90FDBu }, // atan(100000000) = 1.57079637
    { 0xBF000000u, 0xBEED6338u }, // atan(-0.5) = -0.463647604
    { 0xBF800000u, 0xBF490FDBu }, // atan(-1) = -0.785398185
    { 0xC0400000u, 0xBF9FE0BBu }, // atan(-3) = -1.24904573
    { 0xC9742400u, 0xBFC90FD2u }, // atan(-1000000) = -1.5707953
};

constexpr Golden kAsin[] = {
    { 0x00000000u, 0x00000000u }, // asin(0) = 0
    { 0x38D1B717u, 0x38D1B717u }, // asin(9.99999975e-05) = 9.99999975e-05
    { 0x3DCCCCCDu, 0x3DCD2494u }, // asin(0.100000001) = 0.100167423
    { 0x3E800000u, 0x3E815F4Eu }, // asin(0.25) = 0.252680242
    { 0x3ECCCCCDu, 0x3ED2B256u }, // asin(0.400000006) = 0.411516845
    { 0x3F000000u, 0x3F060A92u }, // asin(0.5) = 0.52359879
    { 0x3F19999Au, 0x3F24BC7Eu }, // asin(0.600000024) = 0.643501163
    { 0x3F400000u, 0x3F591A99u }, // asin(0.75) = 0.848062098
    { 0x3F666666u, 0x3F8F549Bu }, // asin(0.899999976) = 1.11976945
    { 0x3F7D70A4u, 0x3FB6F1E4u }, // asin(0.99000001) = 1.42925692
    { 0x3F7FBE77u, 0x3FC35650u }, // asin(0.999000013) = 1.52607155
    { 0x3F800000u, 0x3FC90FDBu }, // asin(1) = 1.57079637
    { 0xBDCCCCCDu, 0xBDCD2494u }, // asin(-0.100000001) = -0.100167423
    { 0xBF000000u, 0xBF060A92u }, // asin(-0.5) = -0.52359879
    { 0xBF19999Au, 0xBF24BC7Eu }, // asin(-0.600000024) = -0.643501163
    { 0xBF666666u, 0xBF8F549Bu }, // asin(-0.899999976) = -1.11976945
    { 0xBF7FBE77u, 0xBFC35650u }, // asin(-0.999000013) = -1.52607155
    { 0xBF800000u, 0xBFC90FDBu }, // asin(-1) = -1.57079637
};

constexpr Golden kAcos[] = {
    { 0x00000000u, 0x3FC90FDBu }, // acos(0) = 1.57079637
    { 0x38D1B717u, 0x3FC90C94u }, // acos(9.99999975e-05) = 1.57069635
    { 0x3DCCCCCDu, 0x3FBC3D91u }, // acos(0.100000001) = 1.47062886
    { 0x3E800000u, 0x3FA8B807u }, // acos(0.25) = 1.31811607
    { 0x3ECCCCCDu, 0x3F946345u }, // acos(0.400000006) = 1.15927947
    { 0x3F000000u, 0x3F860A92u }, // acos(0.5) = 1.04719758
    { 0x3F19999Au, 0x3F6D6338u }, // acos(0.600000024) = 0.927295208
    { 0x3F400000u, 0x3F39051Du }, // acos(0.75) = 0.722734272
    { 0x3F666666u, 0x3EE6ECFEu }, // acos(0.899999976) = 0.451026857
    { 0x3F7D70A4u, 0x3E10EFB5u }, // acos(0.99000001) = 0.14153941
    { 0x3F7FBE77u, 0x3D37315Au }, // acos(0.999000013) = 0.0447247997
    { 0x3F800000u, 0x00000000u }, // acos(1) = 0
    { 0xBDCCCCCDu, 0x3FD5E224u }, // acos(-0.100000001) = 1.67096376
    { 0xBF000000u, 0x40060A92u }, // acos(-0.5) = 2.09439516
    { 0xBF19999Au, 0x400DB70Du }, // acos(-0.600000024) = 2.21429753
    { 0xBF666666u, 0x402C323Bu }, // acos(-0.899999976) = 2.69056582
    { 0xBF7FBE77u, 0x40463315u }, // acos(-0.999000013) = 3.0968678
    { 0xBF800000u, 0x40490FDBu }, // acos(-1) = 3.14159274
};

constexpr Golden kExp[] = {
    { 0x00000000u, 0x3F800000u }, // exp(0) = 1
    { 0x38D1B717u, 0x3F800347u }, // exp(9.99999975e-05) = 1.00010002
    { 0x3DCCCCCDu, 0x3F8D763Eu }, // exp(0.100000001) = 1.10517097
    { 0x3F000000u, 0x3FD3094Cu }, // exp(0.5) = 1.64872122
    { 0x3F800000u, 0x402DF854u }, // exp(1) = 2.71828175
    { 0x3FC00000u, 0x408F69FFu }, // exp(1.5) = 4.48168898
    { 0x40000000u, 0x40EC7326u }, // exp(2) = 7.38905621
    { 0x40A00000u, 0x431469C5u }, // exp(5) = 148.413162
    { 0x41200000u, 0x46AC14EEu }, // exp(10) = 22026.4648
    { 0x41A00000u, 0x4DE75844u }, // exp(20) = 485165184
    { 0x42480000u, 0x638C881Fu }, // exp(50) = 5.18470546e+21
    { 0x42A00000u, 0x792ABBCEu }, // exp(80) = 5.54062248e+34
    { 0x42B00000u, 0x7EF882B7u }, // exp(88) = 1.65163627e+38
    { 0xB8D1B717u, 0x3F7FF972u }, // exp(-9.99999975e-05) = 0.999899983
    { 0xBF000000u, 0x3F1B4598u }, // exp(-0.5) = 0.606530666
    { 0xBF800000u, 0x3EBC5AB2u }, // exp(-1) = 0.36787945
    { 0xC0A00000u, 0x3BDCC9FFu }, // exp(-5) = 0.006737947
    { 0xC1A00000u, 0x310DA433u }, // exp(-20) = 2.06115369e-09
    { 0xC2480000u, 0x1B692BEBu }, // exp(-50) = 1.92874989e-22
    { 0xC2A00000u, 0x05BFECBAu }, // exp(-80) = 1.80485133e-35
    { 0xC2AE0000u, 0x00B33687u }, // exp(-87) = 1.64581145e-38
};

constexpr Golden kLog[] = {
    { 0x3F800000u, 0x00000000u }, // log(1) = 0
    { 0x3F800347u, 0x38D1BD51u }, // log(1.00010002) = 0.000100011595
    { 0x3F7FF972u, 0xB8D1C2AFu }, // log(0.999899983) = -0.000100021593
    { 0x3FC00000u, 0x3ECF991Fu }, // log(1.5) = 0.405465096
    { 0x40000000u, 0x3F317218u }, // log(2) = 0.693147182
    { 0x402DF854u, 0x3F7FFFFFu }, // log(2.71828175) = 0.99999994
    { 0x3F000000u, 0xBF317218u }, // log(0.5) = -0.693147182
    { 0x3DCCCCCDu, 0xC0135D8Eu }, // log(0.100000001) = -2.30258512
    { 0x3C23D70Au, 0xC0935D8Eu }, // log(0.00999999978) = -4.60517025
    { 0x358637BDu, 0xC15D0C55u }, // log(9.99999997e-07) = -13.8155107
    { 0x1E3CE508u, 0xC23834F1u }, // log(9.99999968e-21) = -46.0517006
    { 0x02081CEAu, 0xC2AA642Cu }, // log(9.99999991e-38) = -85.1956482
    { 0x41200000u, 0x40135D8Eu }, // log(10) = 2.30258512
    { 0x42C80000u, 0x40935D8Eu }, // log(100) = 4.60517025
    { 0x4640E400u, 0x4116BC71u }, // log(12345) = 9.4210062
    { 0x501502F9u, 0x41B834F1u }, // log(1e+10) = 23.0258503
    { 0x7149F2CAu, 0x428A27B5u }, // log(1.00000002e+30) = 69.0775528
    { 0x7F61B1E6u, 0x42B13196u }, // log(3.00000001e+38) = 88.5968475
    { 0x3F3504F3u, 0xBEB17219u }, // log(0.707106769) = -0.346573621
    { 0x3F400000u, 0xBE934B11u }, // log(0.75) = -0.287682086
};

constexpr Golden kSqrt[] = {
    { 0x00000000u, 0x00000000u }, // sqrt(0) = 0
    { 0x1E3CE508u, 0x2EDBE6FFu }, // sqrt(9.99999968e-21) = 1.00000001e-10
    { 0x358637BDu, 0x3A83126Fu }, // sqrt(9.99999997e-07) = 0.00100000005
    { 0x3C23D70Au, 0x3DCCCCCDu }, // sqrt(0.00999999978) = 0.100000001
    { 0x3E800000u, 0x3F000000u }, // sqrt(0.25) = 0.5
    { 0x3F000000u, 0x3F3504F3u }, // sqrt(0.5) = 0.707106769
    { 0x3F800000u, 0x3F800000u }, // sqrt(1) = 1
    { 0x40000000u, 0x3FB504F3u }, // sqrt(2) = 1.41421354
    { 0x40400000u, 0x3FDDB3D7u }, // sqrt(3) = 1.73205078
    { 0x40800000u, 0x40000000u }, // sqrt(4) = 2
    { 0x41200000u, 0x404A62C2u }, // sqrt(10) = 3.1622777
    { 0x42C80000u, 0x41200000u }, // sqrt(100) = 10
    { 0x4640E400u, 0x42DE3753u }, // sqrt(12345) = 111.108055
    { 0x501502F9u, 0x47C35000u }, // sqrt(1e+10) = 100000
    { 0x7F61B1E6u, 0x5F705ECEu }, // sqrt(3.00000001e+38) = 1.73205077e+19
};

constexpr Golden kRsqrt[] = {
    { 0x1E3CE508u, 0x501502F9u }, // rsqrt(9.99999968e-21) = 1e+10
    { 0x358637BDu, 0x447A0000u }, // rsqrt(9.99999997e-07) = 1000
    { 0x3C23D70Au, 0x41200000u }, // rsqrt(0.00999999978) = 10
    { 0x3E800000u, 0x40000000u }, // rsqrt(0.25) = 2
    { 0x3F000000u, 0x3FB504F3u }, // rsqrt(0.5) = 1.41421354
    { 0x3F800000u, 0x3F800000u }, // rsqrt(1) = 1
    { 0x40000000u, 0x3F3504F3u }, // rsqrt(2) = 0.707106769
    { 0x40400000u, 0x3F13CD3Au }, // rsqrt(3) = 0.577350259
    { 0x40800000u, 0x3F000000u }, // rsqrt(4) = 0.5
    { 0x41200000u, 0x3EA1E89Bu }, // rsqrt(10) = 0.316227764
    { 0x42C80000u, 0x3DCCCCCDu }, // rsqrt(100) = 0.100000001
    { 0x4640E400u, 0x3C1375C6u }, // rsqrt(12345) = 0.00900024734
    { 0x501502F9u, 0x3727C5ACu }, // rsqrt(1e+10) = 9.99999975e-06
    { 0x7F61B1E6u, 0x1F8852AFu }, // rsqrt(3.00000001e+38) = 5.77350289e-20
};

constexpr Golden2 kAtan2[] = {
    { 0x00000000u, 0x3F800000u, 0x00000000u }, // atan2(0, 1) = 0
    { 0x3F800000u, 0x3F800000u, 0x3F490FDBu }, // atan2(1, 1) = 0.785398185
    { 0x3F800000u, 0x00000000u, 0x3FC90FDBu }, // atan2(1, 0) = 1.57079637
    { 0x3F800000u, 0xBF800000u, 0x4016CBE4u }, // atan2(1, -1) = 2.3561945
    { 0x00000000u, 0xBF800000u, 0x40490FDBu }, // atan2(0, -1) = 3.14159274
    { 0xBF800000u, 0xBF800000u, 0xC016CBE4u }, // atan2(-1, -1) = -2.3561945
    { 0xBF800000u, 0x00000000u, 0xBFC90FDBu }, // atan2(-1, 0) = -1.57079637
    { 0xBF800000u, 0x3F800000u, 0xBF490FDBu }, // atan2(-1, 1) = -0.785398185
    { 0x3F000000u, 0x40000000u, 0x3E7ADBB0u }, // atan2(0.5, 2) = 0.244978666
    { 0x40000000u, 0x3F000000u, 0x3FA9B465u }, // atan2(2, 0.5) = 1.3258177
    { 0xC0400000u, 0x3E800000u, 0xBFBE6B7Bu }, // atan2(-3, 0.25) = -1.48765504
    { 0x3E800000u, 0xC0400000u, 0x4043BDABu }, // atan2(0.25, -3) = 3.05845141
    { 0x3A83126Fu, 0x447A0000u, 0x358637BDu }, // atan2(0.00100000005, 1000) = 9.99999997e-07
    { 0x447A0000u, 0xBA83126Fu, 0x3FC90FE3u }, // atan2(1000, -0.00100000005) = 1.57079732
    { 0xC0E00000u, 0xBDCCCCCDu, 0xBFCAE3F0u }, // atan2(-7, -0.100000001) = -1.5850811
};

constexpr Golden2 kPow[] = {
    { 0x40000000u, 0x41200000u, 0x44800000u }, // pow(2, 10) = 1024
    { 0x40000000u, 0x3F000000u, 0x3FB504F3u }, // pow(2, 0.5) = 1.41421354
    { 0x41200000u, 0x40400000u, 0x447A0000u }, // pow(10, 3) = 1000
    { 0x41200000u, 0xC0400000u, 0x3A83126Fu }, // pow(10, -3) = 0.00100000005
    { 0x3F000000u, 0x40000000u, 0x3E800000u }, // pow(0.5, 2) = 0.25
    { 0x40400000u, 0x3FC00000u, 0x40A646E1u }, // pow(3, 1.5) = 5.19615221
    { 0x3FC00000u, 0x41A00000u, 0x454FD41Cu }, // pow(1.5, 20) = 3325.25684
    { 0x42C80000u, 0x3E800000u, 0x404A62C2u }, // pow(100, 0.25) = 3.1622777
    { 0x40E00000u, 0xBF800000u, 0x3E124925u }, // pow(7, -1) = 0.142857149
    { 0x3F800000u, 0x42C80000u, 0x3F800000u }, // pow(1, 100) = 1
    { 0x3F666666u, 0x42480000u, 0x3BA8E0F1u }, // pow(0.899999976, 50) = 0.00515376823
    { 0x40000000u, 0xC1A00000u, 0x35800000u }, // pow(2, -20) = 9.53674316e-07
    { 0x501502F9u, 0x3DCCCCCDu, 0x41200000u }, // pow(1e+10, 0.100000001) = 10
    { 0x40A00000u, 0x00000000u, 0x3F800000u }, // pow(5, 0) = 1
};

// clang-format on

// Checks every entry within `max_units` (ulps, or 2^-24 near zero) and logs the worst.
template<usize N, typename Fn>
void check_table(test::Context& ember_ctx, const char* name, const Golden (&table)[N], u32 max_units, Fn fn)
{
    u32 worst = 0;

    for (const Golden& entry : table)
    {
        const f32 input = math::float_from_bits(entry.input);
        const f32 expected = math::float_from_bits(entry.expected);
        const f32 actual = fn(input);
        const u32 units = math_tests::error_units(actual, expected);
        worst = units > worst ? units : worst;

        if (!EMBER_CHECK_ULPS(actual, expected, max_units))
        {
            char text[48];
            test::format_any(text, sizeof(text), input);
            log::error(log::Channel::Test, "  at %s(%s)", name, text);
        }
    }

    log::info(log::Channel::Test, "%s: worst %u ulps over %u golden values (tolerance %u)", name, worst,
              static_cast<u32>(N), max_units);
}

// pow is exp(y log x): log's rounding error is multiplied by |y ln x| on its way into exp.
u32 pow_tolerance(f32 x, f32 y)
{
    return 2 + static_cast<u32>(math::ceil(2.0f * math::abs(y * math::log(x))));
}

// For two-argument functions: `tolerance(x, y)` gives each entry's limit; the log reports the
// worst error and the worst error relative to its limit.
template<usize N, typename Fn, typename Tolerance>
void check_table(test::Context& ember_ctx, const char* name, const Golden2 (&table)[N], Tolerance tolerance, Fn fn)
{
    u32 worst = 0;
    u32 worst_limit = 0;

    for (const Golden2& entry : table)
    {
        const f32 x = math::float_from_bits(entry.x);
        const f32 y = math::float_from_bits(entry.y);
        const f32 expected = math::float_from_bits(entry.expected);
        const f32 actual = fn(x, y);
        const u32 max_units = tolerance(x, y);
        const u32 units = math_tests::error_units(actual, expected);

        if (units > worst)
        {
            worst = units;
            worst_limit = max_units;
        }

        if (!EMBER_CHECK_ULPS(actual, expected, max_units))
        {
            char x_text[48];
            char y_text[48];
            test::format_any(x_text, sizeof(x_text), x);
            test::format_any(y_text, sizeof(y_text), y);
            log::error(log::Channel::Test, "  at %s(%s, %s)", name, x_text, y_text);
        }
    }

    log::info(log::Channel::Test, "%s: worst %u ulps over %u golden values (tolerance there %u)", name, worst,
              static_cast<u32>(N), worst_limit);
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Golden values
// ------------------------------------------------------------------------------------------------

EMBER_TEST(MathScalar, GoldenSinCos)
{
    check_table(ember_ctx, "sin", kSin, 2, [](f32 x) { return math::sin(x); });
    check_table(ember_ctx, "cos", kCos, 2, [](f32 x) { return math::cos(x); });
    check_table(ember_ctx, "tan", kTan, 4, [](f32 x) { return math::tan(x); });
}

EMBER_TEST(MathScalar, GoldenInverseTrigonometry)
{
    check_table(ember_ctx, "atan", kAtan, 2, [](f32 x) { return math::atan(x); });
    check_table(ember_ctx, "asin", kAsin, 2, [](f32 x) { return math::asin(x); });
    check_table(ember_ctx, "acos", kAcos, 2, [](f32 x) { return math::acos(x); });
    check_table(
        ember_ctx, "atan2", kAtan2, [](f32, f32) { return 2u; }, [](f32 y, f32 x) { return math::atan2(y, x); });
}

EMBER_TEST(MathScalar, GoldenExpLogPow)
{
    check_table(ember_ctx, "exp", kExp, 2, [](f32 x) { return math::exp(x); });
    check_table(ember_ctx, "log", kLog, 2, [](f32 x) { return math::log(x); });
    check_table(ember_ctx, "pow", kPow, pow_tolerance, [](f32 x, f32 y) { return math::pow(x, y); });
}

EMBER_TEST(MathScalar, GoldenSqrt)
{
    check_table(ember_ctx, "sqrt", kSqrt, 1, [](f32 x) { return math::sqrt(x); });
    check_table(ember_ctx, "rsqrt", kRsqrt, 2, [](f32 x) { return math::rsqrt(x); });
}

// ------------------------------------------------------------------------------------------------
// Identities over dense sweeps
// ------------------------------------------------------------------------------------------------

EMBER_TEST(MathScalar, SinCosIdentities)
{
    Random random{ 0x5111C05u };

    for (u32 i = 0; i < 4000; ++i)
    {
        const f32 x = random.uniform(-50.0f, 50.0f);
        const f32 s = math::sin(x);
        const f32 c = math::cos(x);

        f32 sincos_s;
        f32 sincos_c;
        math::sincos(x, &sincos_s, &sincos_c);

        // One reduction and the same polynomials: identical bits.
        EMBER_CHECK_EQ(math::bits_of(sincos_s), math::bits_of(s));
        EMBER_CHECK_EQ(math::bits_of(sincos_c), math::bits_of(c));

        // Odd and even, exactly (the reduction works on |x|).
        EMBER_CHECK_EQ(math::bits_of(math::sin(-x)), math::bits_of(-s));
        EMBER_CHECK_EQ(math::bits_of(math::cos(-x)), math::bits_of(c));

        EMBER_CHECK_NEAR(s * s + c * c, 1.0f, 4.0e-7f);
        EMBER_CHECK(s >= -1.0f && s <= 1.0f && c >= -1.0f && c <= 1.0f);
    }
}

EMBER_TEST(MathScalar, InverseIdentities)
{
    Random random{ 0xA7A9u };

    for (u32 i = 0; i < 2000; ++i)
    {
        // Away from +-pi/2, where asin's slope makes the round trip lose digits.
        const f32 x = random.uniform(-1.2f, 1.2f);
        EMBER_CHECK_NEAR(math::asin(math::sin(x)), x, 1.0e-6f);
        if (math::abs(x) > 0.2f) // cos is flat near 0, so the round trip cannot recover x there
        {
            EMBER_CHECK_NEAR(math::acos(math::cos(x)), math::abs(x), 2.0e-6f);
        }
        EMBER_CHECK_NEAR(math::atan(math::tan(x)), x, 1.0e-6f);
        EMBER_CHECK_EQ(math::bits_of(math::atan(-x)), math::bits_of(-math::atan(x)));
        EMBER_CHECK_EQ(math::bits_of(math::asin(-x * 0.8f)), math::bits_of(-math::asin(x * 0.8f)));

        // atan2 agrees with atan in the right half-plane and with the quadrant elsewhere.
        const f32 y = random.uniform(-10.0f, 10.0f);
        const f32 w = random.uniform(0.01f, 10.0f);
        EMBER_CHECK_ULPS(math::atan2(y, w), math::atan(y / w), 1);
        const f32 left = math::atan2(y, -w);
        EMBER_CHECK(y >= 0.0f ? left >= math::kHalfPi : left <= -math::kHalfPi);
    }
}

EMBER_TEST(MathScalar, ExpLogIdentities)
{
    Random random{ 0xE4Bu };

    for (u32 i = 0; i < 2000; ++i)
    {
        // Log-uniform over [1e-30, 1e30].
        const f32 x = math::exp(random.uniform(-69.0f, 69.0f));
        // exp multiplies log's error by |ln x|, as for pow.
        EMBER_CHECK_ULPS(math::exp(math::log(x)), x, pow_tolerance(x, 1.0f));
        EMBER_CHECK(math::exp(math::log(x)) > 0.0f);

        const f32 a = random.uniform(-20.0f, 20.0f);
        const f32 b = random.uniform(-20.0f, 20.0f);
        EMBER_CHECK_ULPS(math::exp(a) * math::exp(b), math::exp(a + b), 32);

        const f32 base = random.uniform(0.1f, 10.0f);
        // The references round too: one more ulp for each of their operations.
        EMBER_CHECK_ULPS(math::pow(base, 3.0f), base * base * base, pow_tolerance(base, 3.0f) + 2);
        EMBER_CHECK_ULPS(math::pow(base, 0.5f), math::sqrt(base), pow_tolerance(base, 0.5f) + 1);
        EMBER_CHECK_ULPS(math::pow(base, -1.0f), 1.0f / base, pow_tolerance(base, -1.0f) + 1);
    }
}

// ------------------------------------------------------------------------------------------------
// Edge semantics: what the EE does, on both platforms
// ------------------------------------------------------------------------------------------------

EMBER_TEST(MathScalar, EdgeSemantics)
{
    EMBER_CHECK_EQ(math::sqrt(-4.0f), 2.0f); // sqrt.s takes the magnitude
    EMBER_CHECK_EQ(math::sqrt(0.0f), 0.0f);
    EMBER_CHECK(math::rsqrt(0.0f) >= math::kFloatMax); // saturates (further on EE hardware)
    EMBER_CHECK(math::is_finite(math::rsqrt(0.0f)));

    EMBER_CHECK_EQ(math::sin(0.0f), 0.0f);
    EMBER_CHECK_EQ(math::cos(0.0f), 1.0f);
    EMBER_CHECK_EQ(math::tan(0.0f), 0.0f);

    EMBER_CHECK_EQ(math::atan2(0.0f, 0.0f), 0.0f);
    EMBER_CHECK_EQ(math::atan2(1.0f, 0.0f), math::kHalfPi);
    EMBER_CHECK_EQ(math::atan2(-1.0f, 0.0f), -math::kHalfPi);
    EMBER_CHECK_EQ(math::atan2(0.0f, -1.0f), math::kPi);
    EMBER_CHECK_EQ(math::atan(0.0f), 0.0f);

    EMBER_CHECK_EQ(math::asin(1.5f), math::kHalfPi);
    EMBER_CHECK_EQ(math::asin(-1.5f), -math::kHalfPi);
    EMBER_CHECK_EQ(math::acos(2.0f), 0.0f);
    EMBER_CHECK_EQ(math::acos(-2.0f), math::kPi);

    EMBER_CHECK_EQ(math::exp(0.0f), 1.0f);
    EMBER_CHECK_EQ(math::exp(100.0f), math::kFloatMax);
    EMBER_CHECK_EQ(math::exp(-100.0f), 0.0f);
    EMBER_CHECK(math::exp(88.7f) <= math::kFloatMax && math::exp(88.7f) > 3.0e38f);
    EMBER_CHECK(math::exp(-87.0f) >= math::kFloatMin);

    EMBER_CHECK_EQ(math::log(1.0f), 0.0f);
    EMBER_CHECK_EQ(math::log(0.0f), -math::kFloatMax);

    EMBER_CHECK_EQ(math::pow(0.0f, 2.0f), 0.0f);
    EMBER_CHECK_EQ(math::pow(0.0f, 0.0f), 1.0f);
    EMBER_CHECK_EQ(math::pow(0.0f, -1.0f), math::kFloatMax);
    EMBER_CHECK_EQ(math::pow(2.0f, 0.0f), 1.0f);
    EMBER_CHECK_EQ(math::pow(1.0f, 1000.0f), 1.0f);

    // normalize(zero) is zero on both platforms, not NaN.
    const Vec3 zero = normalize(Vec3{ 0.0f, 0.0f, 0.0f });
    EMBER_CHECK_EQ(zero.x, 0.0f);
    EMBER_CHECK_EQ(zero.y, 0.0f);
    EMBER_CHECK_EQ(zero.z, 0.0f);

    EMBER_CHECK(math::is_finite(1.0f));
    EMBER_CHECK(math::is_finite(math::kFloatMax));
#if !EMBER_PLATFORM_PS2
    EMBER_CHECK(!math::is_finite(math::float_from_bits(0x7F800000u))); // +Inf
    EMBER_CHECK(!math::is_finite(math::float_from_bits(0x7FC00000u))); // NaN
#endif                                                                 // !EMBER_PLATFORM_PS2
}

// ------------------------------------------------------------------------------------------------
// Rounding and the basics
// ------------------------------------------------------------------------------------------------

EMBER_TEST(MathScalar, Rounding)
{
    const f32 just_below_half = math::float_from_bits(0x3EFFFFFFu); // 0.49999997

    EMBER_CHECK_EQ(math::floor(2.5f), 2.0f);
    EMBER_CHECK_EQ(math::floor(-2.5f), -3.0f);
    EMBER_CHECK_EQ(math::floor(-2.0f), -2.0f);
    EMBER_CHECK_EQ(math::floor(1.0e-10f), 0.0f);
    EMBER_CHECK_EQ(math::floor(-1.0e-10f), -1.0f);
    EMBER_CHECK_EQ(math::ceil(2.5f), 3.0f);
    EMBER_CHECK_EQ(math::ceil(-2.5f), -2.0f);
    EMBER_CHECK_EQ(math::ceil(1.0e-10f), 1.0f);
    EMBER_CHECK_EQ(math::ceil(-1.0e-10f), 0.0f);
    EMBER_CHECK_EQ(math::trunc(-2.7f), -2.0f);
    EMBER_CHECK_EQ(math::trunc(2.7f), 2.0f);
    EMBER_CHECK_EQ(math::round(2.5f), 3.0f);
    EMBER_CHECK_EQ(math::round(-2.5f), -3.0f);
    EMBER_CHECK_EQ(math::round(2.4f), 2.0f);
    EMBER_CHECK_EQ(math::round(just_below_half), 0.0f);
    EMBER_CHECK_EQ(math::round(-just_below_half), 0.0f);

    // Across 2^23, where every float is an integer, and far past the s32 range.
    EMBER_CHECK_EQ(math::floor(8388607.5f), 8388607.0f);
    EMBER_CHECK_EQ(math::ceil(8388607.5f), 8388608.0f);
    EMBER_CHECK_EQ(math::floor(-8388607.5f), -8388608.0f);
    EMBER_CHECK_EQ(math::floor(8388609.0f), 8388609.0f);
    EMBER_CHECK_EQ(math::floor(1.0e10f), 1.0e10f);
    EMBER_CHECK_EQ(math::ceil(-1.0e10f), -1.0e10f);
    EMBER_CHECK_EQ(math::round(-1.0e20f), -1.0e20f);

    EMBER_CHECK_EQ(math::fmod(7.0f, 3.0f), 1.0f);
    EMBER_CHECK_EQ(math::fmod(-7.0f, 3.0f), -1.0f);
    EMBER_CHECK_EQ(math::fmod(5.5f, 2.0f), 1.5f);
    EMBER_CHECK_EQ(math::fmod(1.0f, 4.0f), 1.0f);
}

EMBER_TEST(MathScalar, Basics)
{
    EMBER_CHECK_EQ(math::abs(-3.0f), 3.0f);
    EMBER_CHECK_EQ(math::min(2.0f, -1.0f), -1.0f);
    EMBER_CHECK_EQ(math::max(2.0f, -1.0f), 2.0f);
    EMBER_CHECK_EQ(math::clamp(5.0f, 0.0f, 1.0f), 1.0f);
    EMBER_CHECK_EQ(math::clamp(-5.0f, 0.0f, 1.0f), 0.0f);
    EMBER_CHECK_EQ(math::clamp(0.25f, 0.0f, 1.0f), 0.25f);
    EMBER_CHECK_EQ(math::saturate(1.5f), 1.0f);
    EMBER_CHECK_EQ(math::lerp(2.0f, 4.0f, 0.0f), 2.0f);
    EMBER_CHECK_EQ(math::lerp(2.0f, 4.0f, 0.5f), 3.0f);
    EMBER_CHECK_NEAR(math::deg_to_rad(180.0f), math::kPi, 4.0e-7f);
    EMBER_CHECK_NEAR(math::rad_to_deg(math::kHalfPi), 90.0f, 1.0e-5f);
    EMBER_CHECK_EQ(math::bits_of(math::float_from_bits(0x3DCCCCCDu)), 0x3DCCCCCDu);
}

// ------------------------------------------------------------------------------------------------
// PC only: a dense sweep against the platform's libm (float functions, no <cmath>, no double)
// ------------------------------------------------------------------------------------------------

#if !EMBER_PLATFORM_PS2

namespace
{

// `tolerance(x)` gives each point's limit.
template<typename Fn, typename Reference, typename Tolerance>
void sweep(test::Context& ember_ctx, const char* name, f32 low, f32 high, Tolerance tolerance, Fn fn,
           Reference reference)
{
    constexpr u32 kSteps = 20000;
    u32 worst = 0;
    f32 worst_at = low;
    u32 failures = 0;

    for (u32 i = 0; i <= kSteps; ++i)
    {
        const f32 x = low + (high - low) * (static_cast<f32>(i) / static_cast<f32>(kSteps));
        const u32 units = math_tests::error_units(fn(x), reference(x));
        failures += units > tolerance(x) ? 1 : 0;

        if (units > worst)
        {
            worst = units;
            worst_at = x;
        }
    }

    char at[48];
    test::format_any(at, sizeof(at), worst_at);
    log::info(log::Channel::Test, "%s on [%d, %d]: worst %u ulps against libm, at %s", name, static_cast<s32>(low),
              static_cast<s32>(high), worst, at);
    EMBER_CHECK_EQ(failures, 0u);
}

// libm's float functions are within an ulp of exact, so these allow one more than the tables.
constexpr auto ulps(u32 count)
{
    return [count](f32)
    {
        return count;
    };
}

} // namespace

EMBER_TEST(MathScalar, SweepAgainstLibm)
{
    sweep(
        ember_ctx, "sin", -100.0f, 100.0f, ulps(3), [](f32 x) { return math::sin(x); },
        [](f32 x) { return __builtin_sinf(x); });
    sweep(
        ember_ctx, "cos", -100.0f, 100.0f, ulps(3), [](f32 x) { return math::cos(x); },
        [](f32 x) { return __builtin_cosf(x); });
    sweep(
        ember_ctx, "tan", -1.5f, 1.5f, ulps(5), [](f32 x) { return math::tan(x); },
        [](f32 x) { return __builtin_tanf(x); });
    sweep(
        ember_ctx, "atan", -100.0f, 100.0f, ulps(3), [](f32 x) { return math::atan(x); },
        [](f32 x) { return __builtin_atanf(x); });
    sweep(
        ember_ctx, "asin", -1.0f, 1.0f, ulps(3), [](f32 x) { return math::asin(x); },
        [](f32 x) { return __builtin_asinf(x); });
    sweep(
        ember_ctx, "acos", -1.0f, 1.0f, ulps(3), [](f32 x) { return math::acos(x); },
        [](f32 x) { return __builtin_acosf(x); });
    sweep(
        ember_ctx, "exp", -87.0f, 88.0f, ulps(3), [](f32 x) { return math::exp(x); },
        [](f32 x) { return __builtin_expf(x); });
    sweep(
        ember_ctx, "log", 0.001f, 1000.0f, ulps(3), [](f32 x) { return math::log(x); },
        [](f32 x) { return __builtin_logf(x); });
    sweep(
        ember_ctx, "pow(x, 2.5)", 0.01f, 100.0f, [](f32 x) { return pow_tolerance(x, 2.5f) + 1; },
        [](f32 x) { return math::pow(x, 2.5f); }, [](f32 x) { return __builtin_powf(x, 2.5f); });
}

#endif // !EMBER_PLATFORM_PS2
