/*
 * TRAKTOR
 * Copyright (c) 2026 Anders Pistol.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace traktor::hf
{

/*! Pseudo random hash of lattice point.
 * \ingroup Heightfield
 */
inline uint32_t noiseHash(int32_t x, int32_t z, uint32_t seed)
{
	uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)z * 0xd8163841u ^ seed * 0xcb1ab31fu;
	h ^= h >> 13;
	h *= 0x85ebca6bu;
	h ^= h >> 16;
	return h;
}

/*! Pseudo random hash of lattice point in three dimensions.
 * \ingroup Heightfield
 */
inline uint32_t noiseHash(int32_t x, int32_t y, int32_t z, uint32_t seed)
{
	return noiseHash(x, z, seed ^ (uint32_t)y * 0x9e3779b1u);
}

/*! Table of unit vectors, evenly spaced around circle.
 * \ingroup Heightfield
 */
struct NoiseDirections
{
	float x[65536];
	float z[65536];

	NoiseDirections()
	{
		for (int32_t i = 0; i < 65536; ++i)
		{
			const float a = i * (6.2831853f / 65536.0f);
			x[i] = std::cos(a);
			z[i] = std::sin(a);
		}
	}
};

inline const NoiseDirections c_noiseDirections;

/*! Gradient noise, roughly in [-0.7, 0.7], with one lattice point per unit.
 * \ingroup Heightfield
 */
inline float gradientNoise(float x, float z, uint32_t seed)
{
	const float fx = std::floor(x);
	const float fz = std::floor(z);
	const int32_t ix = (int32_t)fx;
	const int32_t iz = (int32_t)fz;
	const float dx = x - fx;
	const float dz = z - fz;
	const float u = dx * dx * dx * (dx * (dx * 6.0f - 15.0f) + 10.0f);
	const float v = dz * dz * dz * (dz * (dz * 6.0f - 15.0f) + 10.0f);

	float g[4];
	const int32_t cx[] = { 0, 1, 0, 1 };
	const int32_t cz[] = { 0, 0, 1, 1 };
	for (int32_t i = 0; i < 4; ++i)
	{
		const uint32_t d = noiseHash(ix + cx[i], iz + cz[i], seed) & 0xffff;
		g[i] = c_noiseDirections.x[d] * (dx - cx[i]) + c_noiseDirections.z[d] * (dz - cz[i]);
	}

	const float ab = g[0] + (g[1] - g[0]) * u;
	const float cd = g[2] + (g[3] - g[2]) * u;
	return ab + (cd - ab) * v;
}

/*! Gradient noise in three dimensions, roughly in [-0.9, 0.9], with one lattice point per unit.
 * \ingroup Heightfield
 */
inline float gradientNoise(float x, float y, float z, uint32_t seed)
{
	const float fx = std::floor(x);
	const float fy = std::floor(y);
	const float fz = std::floor(z);
	const int32_t ix = (int32_t)fx;
	const int32_t iy = (int32_t)fy;
	const int32_t iz = (int32_t)fz;
	const float dx = x - fx;
	const float dy = y - fy;
	const float dz = z - fz;
	const float u = dx * dx * dx * (dx * (dx * 6.0f - 15.0f) + 10.0f);
	const float v = dy * dy * dy * (dy * (dy * 6.0f - 15.0f) + 10.0f);
	const float w = dz * dz * dz * (dz * (dz * 6.0f - 15.0f) + 10.0f);

	// Gradients are uniform on unit sphere, height uniform and angle around uniform.
	float g[8];
	for (int32_t i = 0; i < 8; ++i)
	{
		const int32_t cx = i & 1;
		const int32_t cy = (i >> 1) & 1;
		const int32_t cz = (i >> 2) & 1;
		const uint32_t h = noiseHash(ix + cx, iy + cy, iz + cz, seed);
		const float gy = (h & 0xffff) * (2.0f / 65535.0f) - 1.0f;
		const uint32_t d = h >> 16;
		const float r = std::sqrt(std::max(1.0f - gy * gy, 0.0f));
		g[i] = r * c_noiseDirections.x[d] * (dx - cx) + gy * (dy - cy) + r * c_noiseDirections.z[d] * (dz - cz);
	}

	const float x00 = g[0] + (g[1] - g[0]) * u;
	const float x10 = g[2] + (g[3] - g[2]) * u;
	const float x01 = g[4] + (g[5] - g[4]) * u;
	const float x11 = g[6] + (g[7] - g[6]) * u;
	const float y0 = x00 + (x10 - x00) * v;
	const float y1 = x01 + (x11 - x01) * v;
	return y0 + (y1 - y0) * w;
}

/*! Fractal sum of gradient noise, in [-1, 1], of octaves which halve in amplitude.
 * \ingroup Heightfield
 */
inline float fbmNoise(float x, float z, int32_t octaves, uint32_t seed)
{
	float sum = 0.0f, amplitude = 1.0f, amplitudes = 0.0f;
	for (int32_t i = 0; i < octaves; ++i)
	{
		sum += amplitude * gradientNoise(x, z, seed + i * 17);
		amplitudes += amplitude;
		amplitude *= 0.5f;
		x = x * 2.03f + 13.7f;
		z = z * 2.03f + 7.3f;
	}
	return (amplitudes > 0.0f) ? std::clamp(1.4f * sum / amplitudes, -1.0f, 1.0f) : 0.0f;
}

/*! Ridged fractal noise, in [0, 1], sharp ridges where gradient noise cross zero; finer octaves weighted by coarser.
 * \ingroup Heightfield
 */
inline float ridgedNoise(float x, float z, int32_t octaves, uint32_t seed)
{
	float sum = 0.0f, amplitude = 1.0f, amplitudes = 0.0f, weight = 1.0f;
	for (int32_t i = 0; i < octaves; ++i)
	{
		float n = std::clamp(1.0f - std::abs(gradientNoise(x, z, seed + i * 31) * 1.4f), 0.0f, 1.0f);
		n = n * n * weight;
		weight = std::clamp(n * 1.8f, 0.0f, 1.0f);
		sum += n * amplitude;
		amplitudes += amplitude;
		amplitude *= 0.5f;
		x = x * 2.07f + 3.1f;
		z = z * 2.07f + 9.4f;
	}
	return (amplitudes > 0.0f) ? sum / amplitudes : 0.0f;
}

/*! Ridged fractal noise in three dimensions, in [0, 1], sharp ridges where gradient noise cross zero; finer octaves weighted by coarser.
 * \ingroup Heightfield
 */
inline float ridgedNoise(float x, float y, float z, int32_t octaves, uint32_t seed)
{
	float sum = 0.0f, amplitude = 1.0f, amplitudes = 0.0f, weight = 1.0f;
	for (int32_t i = 0; i < octaves; ++i)
	{
		float n = std::clamp(1.0f - std::abs(gradientNoise(x, y, z, seed + i * 31) * 1.4f), 0.0f, 1.0f);
		n = n * n * weight;
		weight = std::clamp(n * 1.8f, 0.0f, 1.0f);
		sum += n * amplitude;
		amplitudes += amplitude;
		amplitude *= 0.5f;
		x = x * 2.07f + 3.1f;
		y = y * 2.07f + 5.3f;
		z = z * 2.07f + 9.4f;
	}
	return (amplitudes > 0.0f) ? sum / amplitudes : 0.0f;
}

}
