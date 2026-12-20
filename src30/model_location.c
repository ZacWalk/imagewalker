// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: GPS coordinate math and DMS/decimal formatting.

#include "model_location.h"

#include <stdio.h>

double iw3_gps_distance_km(iw3_gps a, iw3_gps other)
{
	if (!iw3_gps_is_valid(a) || !iw3_gps_is_valid(other))
	{
		return 0.0;
	}
	const double r_earth = 6371.0;
	const double d_lat = iw3_deg2rad(other.latitude - a.latitude);
	const double d_lon = iw3_deg2rad(other.longitude - a.longitude);
	const double lat1 = iw3_deg2rad(a.latitude);
	const double lat2 = iw3_deg2rad(other.latitude);
	const double sin_lat = sin(d_lat / 2.0);
	const double sin_lon = sin(d_lon / 2.0);
	const double h = sin_lat * sin_lat + cos(lat1) * cos(lat2) * sin_lon * sin_lon;
	const double c = 2.0 * atan2(sqrt(h), sqrt(1.0 - h));
	return r_earth * c;
}

void iw3_gps_decimal_to_dms(double coord, uint32_t* deg, uint32_t* min, uint32_t* sec)
{
	const double abs_val = fabs(coord);
	const uint32_t d = (uint32_t)floor(abs_val);
	const double rem_min = (abs_val - (double)d) * 60.0;
	const uint32_t m = (uint32_t)floor(rem_min);
	const double rem_sec = (rem_min - (double)m) * 60.0;
	uint32_t s = (uint32_t)round(rem_sec);
	uint32_t final_d = d;
	uint32_t final_m = m;
	if (s >= 60)
	{
		s = 0;
		final_m += 1;
	}
	if (final_m >= 60)
	{
		final_m = 0;
		final_d += 1;
	}
	if (deg != NULL)
	{
		*deg = final_d;
	}
	if (min != NULL)
	{
		*min = final_m;
	}
	if (sec != NULL)
	{
		*sec = s;
	}
}

dd_string iw3_gps_decimal_to_dms_str(double coord, bool is_ns, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0)
	{
		return dd_string_make(NULL, 0);
	}
	uint32_t d = 0;
	uint32_t m = 0;
	uint32_t s = 0;
	iw3_gps_decimal_to_dms(coord, &d, &m, &s);
	const char dir = is_ns ? (coord >= 0.0 ? 'N' : 'S') : (coord >= 0.0 ? 'E' : 'W');
	const int n = snprintf((char*)out.p, out.len, "%u,%u,%u%c", d, m, s, dir);
	if (n <= 0 || (size_t)n >= out.len)
	{
		out.p[0] = 0;
		return dd_string_make(NULL, 0);
	}
	return dd_string_make(out.p, (size_t)n);
}

dd_string iw3_gps_str(iw3_gps g, dd_slice_u8 out)
{
	if (out.p == NULL || out.len == 0 || !iw3_gps_is_valid(g))
	{
		if (out.p != NULL && out.len > 0)
		{
			out.p[0] = 0;
		}
		return dd_string_make(NULL, 0);
	}
	const int n = snprintf((char*)out.p, out.len, "%.6f, %.6f", g.latitude, g.longitude);
	if (n <= 0 || (size_t)n >= out.len)
	{
		out.p[0] = 0;
		return dd_string_make(NULL, 0);
	}
	return dd_string_make(out.p, (size_t)n);
}

double iw3_gps_dms_to_decimal(int32_t deg, int32_t min, int32_t sec)
{
	const int32_t sign = deg < 0 ? -1 : 1;
	const double abs_deg = (double)(deg < 0 ? -deg : deg);
	return (double)sign * (abs_deg + (double)min / 60.0 + (double)sec / 3600.0);
}
