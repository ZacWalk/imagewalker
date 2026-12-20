// This file is part of ImageWalker 3.0, a minimal photo and video browser
// Copyright 2026  Zac Walker
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Purpose: GPS coordinate structures and geographic math helpers used by ImageWalker 3.0's metadata.

#ifndef IW3_MODEL_LOCATION_H
#define IW3_MODEL_LOCATION_H

#include "iw3_base.h"

#include <math.h>

#ifdef __cplusplus
extern "C"
{
#endif

enum
{
	IW3_GPS_INVALID_COORDINATE = 180,
	IW3_GPS_MAX_VALID_LATITUDE = 90
};

typedef struct iw3_gps
{
	double latitude;
	double longitude;
} iw3_gps;

static inline bool iw3_gps_equiv(double a, double b)
{
	return fabs(a - b) < 0.00001;
}

static inline iw3_gps iw3_gps_make(double latitude, double longitude)
{
	iw3_gps g;
	g.latitude = latitude;
	g.longitude = longitude;
	return g;
}

static inline iw3_gps iw3_gps_empty(void)
{
	iw3_gps g;
	g.latitude = (double)IW3_GPS_INVALID_COORDINATE;
	g.longitude = (double)IW3_GPS_INVALID_COORDINATE;
	return g;
}

static inline bool iw3_gps_matches(iw3_gps a, iw3_gps b)
{
	return iw3_gps_equiv(a.latitude, b.latitude) && iw3_gps_equiv(a.longitude, b.longitude);
}

static inline bool iw3_gps_equal(iw3_gps a, iw3_gps b)
{
	return iw3_gps_matches(a, b);
}

static inline bool iw3_gps_is_empty(iw3_gps g)
{
	return iw3_gps_equiv(g.latitude, (double)IW3_GPS_INVALID_COORDINATE) ||
	       iw3_gps_equiv(g.longitude, (double)IW3_GPS_INVALID_COORDINATE);
}

static inline void iw3_gps_clear(iw3_gps* g)
{
	g->latitude = (double)IW3_GPS_INVALID_COORDINATE;
	g->longitude = (double)IW3_GPS_INVALID_COORDINATE;
}

static inline int32_t iw3_gps_cmp(iw3_gps a, iw3_gps b)
{
	if (a.latitude != b.latitude)
	{
		return a.latitude < b.latitude ? -1 : 1;
	}
	if (a.longitude != b.longitude)
	{
		return a.longitude < b.longitude ? -1 : 1;
	}
	return 0;
}

static inline bool iw3_gps_is_valid(iw3_gps g)
{
	return fabs(g.latitude) <= (double)IW3_GPS_MAX_VALID_LATITUDE &&
	       fabs(g.longitude) < (double)IW3_GPS_INVALID_COORDINATE;
}

static inline double iw3_deg2rad(double deg)
{
	return deg * 3.14159265358979323846 / 180.0;
}

static inline double iw3_rad2deg(double rad)
{
	return rad * 180.0 / 3.14159265358979323846;
}

/* Haversine distance in kilometres between a and other. */
double iw3_gps_distance_km(iw3_gps a, iw3_gps other);

/* Formats coord as DMS into out (e.g. "51,30,12N") and returns a view of out. */
dd_string iw3_gps_decimal_to_dms_str(double coord, bool is_ns, dd_slice_u8 out);

/* Formats g into out (e.g. "51.500000, -0.120000") and returns a view of out. */
dd_string iw3_gps_str(iw3_gps g, dd_slice_u8 out);

void iw3_gps_decimal_to_dms(double coord, uint32_t* deg, uint32_t* min, uint32_t* sec);
double iw3_gps_dms_to_decimal(int32_t deg, int32_t min, int32_t sec);

#ifdef __cplusplus
}
#endif

#endif
