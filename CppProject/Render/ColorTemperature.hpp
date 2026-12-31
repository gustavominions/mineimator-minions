#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace CppProject::ColorTemperature
{
	inline std::array<double, 3> Linear(double kelvin)
	{
		struct Lobe
		{
			int channel;
			double amplitude, center, left, right;
		};
		static constexpr Lobe lobes[] = {
			{ 0, 0.362, 442.0, 0.0624, 0.0374 },
			{ 0, 1.056, 599.8, 0.0264, 0.0323 },
			{ 0, -0.065, 501.1, 0.0490, 0.0382 },
			{ 1, 0.821, 568.8, 0.0213, 0.0247 },
			{ 1, 0.286, 530.9, 0.0613, 0.0322 },
			{ 2, 1.217, 437.0, 0.0845, 0.0278 },
			{ 2, 0.681, 459.0, 0.0385, 0.0725 }
		};
		std::array<double, 3> xyz{};
		for (int wavelength = 380; wavelength <= 780; wavelength += 5)
		{
			const double relative = 560.0 / wavelength;
			const double radiance = relative * relative * relative * relative * relative /
				std::expm1(1.438776877e7 / (wavelength * kelvin));
			for (const Lobe& lobe : lobes)
			{
				const double distance = wavelength - lobe.center;
				const double t = distance * (distance < 0.0 ? lobe.left : lobe.right);
				xyz[lobe.channel] += radiance * lobe.amplitude * std::exp(-0.5 * t * t);
			}
		}
		return {
			3.2404542 * xyz[0] - 1.5371385 * xyz[1] - 0.4985314 * xyz[2],
			-0.9692660 * xyz[0] + 1.8760108 * xyz[1] + 0.0415560 * xyz[2],
			0.0556434 * xyz[0] - 0.2040259 * xyz[1] + 1.0572252 * xyz[2]
		};
	}

	inline bool Rgb(double kelvin, std::array<int, 3>& color)
	{
		if (!std::isfinite(kelvin) || kelvin < 1000.0 || kelvin > 20000.0)
			return false;
		if (kelvin == 6500.0)
		{
			color = {255, 255, 255};
			return true;
		}
		static const auto white = Linear(6500.0);
		auto rgb = Linear(kelvin);
		for (int i = 0; i < 3; ++i)
			rgb[i] = std::max(0.0, rgb[i] / white[i]);
		const double peak = std::max({ rgb[0], rgb[1], rgb[2] });
		if (!(peak > 0.0) || !std::isfinite(peak))
			return false;
		color = {int(std::lround(255.0 * rgb[0] / peak)),
			int(std::lround(255.0 * rgb[1] / peak)), int(std::lround(255.0 * rgb[2] / peak))};
		return true;
	}
}
