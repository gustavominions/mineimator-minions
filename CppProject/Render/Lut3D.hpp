#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

namespace CppProject::Render
{
	struct Lut3D
	{
		enum class Type { None, Lut1D, Lut3D };
		Type type = Type::None;
		int size = 0;
		std::string title;
		std::array<double, 3> domainMin{0.0, 0.0, 0.0};
		std::array<double, 3> domainMax{1.0, 1.0, 1.0};
		std::vector<std::array<double, 3>> table;

		bool Valid() const
		{
			if (type == Type::Lut1D)
				return size >= 2 && size <= 65536 && table.size() == static_cast<std::size_t>(size);
			if (type == Type::Lut3D)
				return size >= 2 && size <= 65 && table.size() == static_cast<std::size_t>(size) * size * size;
			return false;
		}

		static bool ParseCube(const std::string& content, Lut3D& out, std::string& error)
		{
			Lut3D parsed;
			std::istringstream stream(content);
			std::string line;
			int lineNo = 0;
			while (std::getline(stream, line))
			{
				++lineNo;
				if (lineNo == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0)
					line.erase(0, 3);
				bool quoted = false;
				for (std::size_t pos = 0; pos < line.size(); ++pos)
				{
					if (line[pos] == '"')
						quoted = !quoted;
					else if (line[pos] == '#' && !quoted)
					{
						line.erase(pos);
						break;
					}
				}
				const auto first = line.find_first_not_of(" \t\r\n");
				if (first == std::string::npos)
					continue;
				line = line.substr(first);
				const auto last = line.find_last_not_of(" \t\r\n");
				if (last != std::string::npos)
					line.erase(last + 1);

				std::istringstream ls(line);
				std::string token;
				ls >> token;
				if (token == "TITLE")
				{
					std::string rest;
					std::getline(ls, rest);
					const auto q1 = rest.find('"');
					const auto q2 = rest.rfind('"');
					if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1)
						parsed.title = rest.substr(q1 + 1, q2 - q1 - 1);
					else
					{
						const auto s = rest.find_first_not_of(" \t");
						if (s != std::string::npos)
							parsed.title = rest.substr(s);
					}
					continue;
				}
				if (token == "LUT_1D_SIZE")
				{
					int n = 0;
					if (!(ls >> n) || n < 2 || n > 65536 || parsed.type != Type::None)
					{
						error = "invalid LUT_1D_SIZE at line " + std::to_string(lineNo);
						return false;
					}
					parsed.type = Type::Lut1D;
					parsed.size = n;
					parsed.table.reserve(static_cast<std::size_t>(n));
					continue;
				}
				if (token == "LUT_3D_SIZE")
				{
					int n = 0;
					if (!(ls >> n) || n < 2 || n > 65 || parsed.type != Type::None)
					{
						error = "invalid LUT_3D_SIZE at line " + std::to_string(lineNo);
						return false;
					}
					parsed.type = Type::Lut3D;
					parsed.size = n;
					parsed.table.reserve(static_cast<std::size_t>(n) * n * n);
					continue;
				}
				if (token == "DOMAIN_MIN" || token == "DOMAIN_MAX")
				{
					double a = 0, b = 0, c = 0;
					if (!(ls >> a >> b >> c) || !std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c))
					{
						error = "invalid " + token + " at line " + std::to_string(lineNo);
						return false;
					}
					if (token == "DOMAIN_MIN")
						parsed.domainMin = {a, b, c};
					else
						parsed.domainMax = {a, b, c};
					continue;
				}
				// Data triple
				std::istringstream ds(line);
				double r = 0, g = 0, b = 0;
				std::string extra;
				if (!(ds >> r >> g >> b) || (ds >> extra) ||
					!std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b))
				{
					error = "invalid LUT entry at line " + std::to_string(lineNo);
					return false;
				}
				parsed.table.push_back({r, g, b});
			}

			for (int k = 0; k < 3; ++k)
			{
				if (!(parsed.domainMax[k] > parsed.domainMin[k]))
				{
					error = "invalid LUT domain range";
					return false;
				}
			}
			if (!parsed.Valid())
			{
				error = "LUT entry count does not match declared size";
				return false;
			}
			out = std::move(parsed);
			error.clear();
			return true;
		}

		std::array<double, 3> Sample(double r, double g, double b) const
		{
			if (!Valid())
				return {r, g, b};
			const double nr = std::clamp((r - domainMin[0]) / (domainMax[0] - domainMin[0]), 0.0, 1.0);
			const double ng = std::clamp((g - domainMin[1]) / (domainMax[1] - domainMin[1]), 0.0, 1.0);
			const double nb = std::clamp((b - domainMin[2]) / (domainMax[2] - domainMin[2]), 0.0, 1.0);
			const double maxIdx = static_cast<double>(size - 1);

			if (type == Type::Lut1D)
			{
				const std::array<double, 3> coords{nr * maxIdx, ng * maxIdx, nb * maxIdx};
				std::array<double, 3> res{};
				for (int c = 0; c < 3; ++c)
				{
					const int i0 = std::clamp(static_cast<int>(std::floor(coords[c])), 0, size - 1);
					const int i1 = std::min(i0 + 1, size - 1);
					const double t = coords[c] - i0;
					res[c] = table[i0][c] * (1.0 - t) + table[i1][c] * t;
				}
				return res;
			}

			// 3D LUT trilinear interpolation (standard .cube order: R fastest, then G, then B)
			const double fr = nr * maxIdx;
			const double fg = ng * maxIdx;
			const double fb = nb * maxIdx;
			const int r0 = std::clamp(static_cast<int>(std::floor(fr)), 0, size - 1);
			const int g0 = std::clamp(static_cast<int>(std::floor(fg)), 0, size - 1);
			const int b0 = std::clamp(static_cast<int>(std::floor(fb)), 0, size - 1);
			const int r1 = std::min(r0 + 1, size - 1);
			const int g1 = std::min(g0 + 1, size - 1);
			const int b1 = std::min(b0 + 1, size - 1);
			const double dr = fr - r0;
			const double dg = fg - g0;
			const double db = fb - b0;

			auto at = [&](int ri, int gi, int bi) -> const std::array<double, 3>& {
				return table[static_cast<std::size_t>(bi) * size * size + static_cast<std::size_t>(gi) * size + ri];
			};
			const auto& c000 = at(r0, g0, b0);
			const auto& c100 = at(r1, g0, b0);
			const auto& c010 = at(r0, g1, b0);
			const auto& c110 = at(r1, g1, b0);
			const auto& c001 = at(r0, g0, b1);
			const auto& c101 = at(r1, g0, b1);
			const auto& c011 = at(r0, g1, b1);
			const auto& c111 = at(r1, g1, b1);

			std::array<double, 3> out{};
			for (int k = 0; k < 3; ++k)
			{
				const double c00 = c000[k] * (1.0 - dr) + c100[k] * dr;
				const double c10 = c010[k] * (1.0 - dr) + c110[k] * dr;
				const double c01 = c001[k] * (1.0 - dr) + c101[k] * dr;
				const double c11 = c011[k] * (1.0 - dr) + c111[k] * dr;
				const double c0 = c00 * (1.0 - dg) + c10 * dg;
				const double c1 = c01 * (1.0 - dg) + c11 * dg;
				out[k] = c0 * (1.0 - db) + c1 * db;
			}
			return out;
		}
	};
}
