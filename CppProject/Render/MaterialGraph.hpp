#pragma once

#include "Render/ColorTemperature.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace CppProject::MaterialGraph
{
	using NodeId = std::uint32_t;
	constexpr std::size_t MaxNodes = 128;
	constexpr std::uint32_t Version = 1;
	constexpr double MaxMagnitude = std::numeric_limits<float>::max();

	enum class Op { Scalar, Color, Add, Subtract, Multiply, Mix, Clamp01, ScaleColor,
		Divide, Minimum, Maximum, Absolute, OneMinus, Gradient, Red, Green, Blue, CombineRgb, RgbLuma,
		Remap01, Smoothstep, Step, HueShift, HsvSaturation, ColorTemperature,
		Power, Sqrt, Sin, Cos, Fract, Floor, BlendScreen, BlendOverlay, ValueNoise, FbmNoise };
	enum class Type { Scalar, Color };
	enum class Socket { Tint, Roughness, Metallic, Emissive, Count };
	enum class Error { None, VersionMismatch, TooManyNodes, InvalidId, DuplicateId, InvalidOp,
		InvalidArity, InvalidConstant, MissingInput, Cycle, TypeMismatch, NumericRange, InvalidOutput, DivisionByZero, InvalidRange, InvalidHsv, InvalidTemperature };

	constexpr std::size_t SocketCount = static_cast<std::size_t>(Socket::Count);

	struct Node
	{
		NodeId id = 0;
		Op op = Op::Scalar;
		std::array<NodeId, 3> inputs{};
		std::array<double, 3> constant{};
	};

	struct Graph
	{
		std::uint32_t version = Version;
		std::vector<Node> nodes;
		std::array<NodeId, SocketCount> outputs{};
	};

	struct Value
	{
		Type type = Type::Scalar;
		std::array<double, 3> data{};
	};

	struct CheckerTintBinding
	{
		NodeId mask = 0;
		std::uint32_t cells = 0;
		std::array<std::array<std::uint8_t, 3>, 2> tint{};
		bool spatial = false;
	};

	enum class GradientAxis { U, V };
	enum class GradientPattern { Ramp, Stripes };
	constexpr std::uint32_t MaxGradientSteps = 256;
	constexpr std::uint32_t MaxStripeCells = 64;

	struct GradientTintBinding
	{
		NodeId node = 0;
		GradientAxis axis = GradientAxis::U;
		std::uint32_t steps = 0;
		std::array<std::array<std::uint8_t, 3>, 2> tint{};
		bool spatial = false;
		GradientPattern pattern = GradientPattern::Ramp;
	};

	struct Compiled
	{
		Graph graph;
		std::array<std::optional<Value>, SocketCount> outputs{};
		std::optional<CheckerTintBinding> checker;
		std::optional<GradientTintBinding> gradient;
		Error error = Error::None;
		NodeId errorNode = 0;
		explicit operator bool() const { return error == Error::None; }
	};

	inline bool Numeric(double value)
	{
		return std::isfinite(value) && std::abs(value) <= MaxMagnitude;
	}

	inline bool ExtendedMath(Op op)
	{
		return op == Op::Divide || op == Op::Minimum || op == Op::Maximum ||
			op == Op::Absolute || op == Op::OneMinus;
	}

	inline bool ChannelExtract(Op op)
	{
		return op == Op::Red || op == Op::Green || op == Op::Blue || op == Op::RgbLuma;
	}

	inline bool ChannelMath(Op op)
	{
		return ChannelExtract(op) || op == Op::CombineRgb;
	}

	inline bool RangeMath(Op op)
	{
		return op == Op::Remap01 || op == Op::Smoothstep || op == Op::Step;
	}

	inline bool HsvMath(Op op)
	{
		return op == Op::HueShift || op == Op::HsvSaturation;
	}

	inline bool BlendMath(Op op)
	{
		return op == Op::BlendScreen || op == Op::BlendOverlay;
	}

	inline bool NoiseMath(Op op)
	{
		return op == Op::ValueNoise || op == Op::FbmNoise;
	}

	inline bool ProceduralMath(Op op)
	{
		return op == Op::Power || op == Op::Sqrt || op == Op::Sin || op == Op::Cos ||
			op == Op::Fract || op == Op::Floor || BlendMath(op) || NoiseMath(op);
	}

	inline double Hash2D(std::int64_t ix, std::int64_t iy, std::int64_t seed)
	{
		std::uint64_t h = static_cast<std::uint64_t>(ix) * 374761393ULL +
			static_cast<std::uint64_t>(iy) * 668265263ULL +
			static_cast<std::uint64_t>(seed) * 2246822519ULL;
		h = (h ^ (h >> 13)) * 1274126177ULL;
		h ^= (h >> 16);
		return static_cast<double>(h & 0xFFFFFFFFULL) / 4294967295.0;
	}

	inline double EvalValueNoise(double x, double y, double seed)
	{
		const std::int64_t ix = static_cast<std::int64_t>(std::floor(x));
		const std::int64_t iy = static_cast<std::int64_t>(std::floor(y));
		const std::int64_t iseed = static_cast<std::int64_t>(std::llround(seed));
		const double fx = x - std::floor(x);
		const double fy = y - std::floor(y);
		const double ux = fx * fx * (3.0 - 2.0 * fx);
		const double uy = fy * fy * (3.0 - 2.0 * fy);
		const double a = Hash2D(ix, iy, iseed);
		const double b = Hash2D(ix + 1, iy, iseed);
		const double c = Hash2D(ix, iy + 1, iseed);
		const double d = Hash2D(ix + 1, iy + 1, iseed);
		const double ab = a + (b - a) * ux;
		const double cd = c + (d - c) * ux;
		return std::clamp(ab + (cd - ab) * uy, 0.0, 1.0);
	}

	inline double EvalFbmNoise(double x, double y, double lacunarity)
	{
		double sum = 0.0, amp = 0.5, norm = 0.0, freq = 1.0;
		for (int oct = 0; oct < 3; ++oct)
		{
			sum += amp * EvalValueNoise(x * freq, y * freq, double(oct * 31 + 7));
			norm += amp;
			amp *= 0.5;
			freq *= lacunarity;
		}
		return norm > 0.0 ? std::clamp(sum / norm, 0.0, 1.0) : 0.0;
	}

	inline std::array<double, 3> AdjustHsv(Op op, const std::array<double, 3>& rgb, double amount)
	{
		const double value = std::max({rgb[0], rgb[1], rgb[2]});
		const double minimum = std::min({rgb[0], rgb[1], rgb[2]});
		const double delta = value - minimum;
		if (delta == 0.0)
			return rgb;
		double turns = 0.0;
		double saturation = delta / value;
		if (op == Op::HueShift)
		{
			turns = amount - std::floor(amount);
			if (turns == 0.0 || turns == 1.0)
				return rgb;
		}
		else
		{
			if (amount == 1.0)
				return rgb;
			saturation = std::min(1.0, saturation * amount);
			if (saturation == 0.0)
				return {value, value, value};
		}

		double hue = value == rgb[0] ? (rgb[1] - rgb[2]) / delta :
			value == rgb[1] ? 2.0 + (rgb[2] - rgb[0]) / delta : 4.0 + (rgb[0] - rgb[1]) / delta;
		hue += turns * 6.0;
		if (hue < 0.0)
			hue += 6.0;
		if (hue >= 6.0)
			hue -= 6.0;
		const int sector = static_cast<int>(hue);
		const double fraction = hue - sector;
		const double chroma = value * saturation;
		const double low = value - chroma;
		const double middle = low + chroma * ((sector & 1) ? 1.0 - fraction : fraction);
		switch (sector)
		{
		case 0: return {value, middle, low};
		case 1: return {middle, value, low};
		case 2: return {low, value, middle};
		case 3: return {low, middle, value};
		case 4: return {middle, low, value};
		default: return {value, low, middle};
		}
	}

	inline int Arity(Op op)
	{
		switch (op)
		{
		case Op::Scalar:
		case Op::Color: return 0;
		case Op::Clamp01:
		case Op::Absolute:
		case Op::OneMinus:
		case Op::Red:
		case Op::Green:
		case Op::Blue:
		case Op::RgbLuma:
		case Op::ColorTemperature:
		case Op::Sqrt:
		case Op::Sin:
		case Op::Cos:
		case Op::Fract:
		case Op::Floor: return 1;
		case Op::Add:
		case Op::Subtract:
		case Op::Multiply:
		case Op::Divide:
		case Op::Minimum:
		case Op::Maximum:
		case Op::Gradient:
		case Op::ScaleColor:
		case Op::Step:
		case Op::HueShift:
		case Op::HsvSaturation:
		case Op::Power:
		case Op::BlendScreen:
		case Op::BlendOverlay: return 2;
		case Op::Mix:
		case Op::CombineRgb:
		case Op::Remap01:
		case Op::Smoothstep:
		case Op::ValueNoise:
		case Op::FbmNoise: return 3;
		}
		return -1;
	}

	inline Compiled Compile(Graph graph)
	{
		Compiled result;
		auto fail = [&](Error error, NodeId id = 0) {
			result.error = error;
			result.errorNode = id;
			return false;
		};
		if (graph.version != Version)
		{
			fail(Error::VersionMismatch);
			return result;
		}
		if (graph.nodes.size() > MaxNodes)
		{
			fail(Error::TooManyNodes);
			return result;
		}

		std::sort(graph.nodes.begin(), graph.nodes.end(),
			[](const Node& a, const Node& b) { return a.id < b.id; });
		for (std::size_t i = 0; i < graph.nodes.size(); ++i)
		{
			Node& node = graph.nodes[i];
			if (!node.id)
			{
				fail(Error::InvalidId, node.id);
				return result;
			}
			if (i && node.id == graph.nodes[i - 1].id)
			{
				fail(Error::DuplicateId, node.id);
				return result;
			}
			const int arity = Arity(node.op);
			if (arity < 0)
			{
				fail(Error::InvalidOp, node.id);
				return result;
			}
			for (int k = 0; k < 3; ++k)
			{
				if (bool(node.inputs[k]) != (k < arity))
				{
					fail(Error::InvalidArity, node.id);
					return result;
				}
				const bool used = node.op == Op::Color || (node.op == Op::Scalar && k == 0);
				if (!Numeric(node.constant[k]) || (!used && node.constant[k] != 0.0))
				{
					fail(Error::InvalidConstant, node.id);
					return result;
				}
				if (node.constant[k] == 0.0)
					node.constant[k] = 0.0;
			}
		}

		const auto missing = graph.nodes.size();
		auto find = [&](NodeId id) {
			const auto it = std::lower_bound(graph.nodes.begin(), graph.nodes.end(), id,
				[](const Node& node, NodeId value) { return node.id < value; });
			return it == graph.nodes.end() || it->id != id ?
				missing : static_cast<std::size_t>(it - graph.nodes.begin());
		};
		std::array<Value, MaxNodes> values{};
		std::array<unsigned char, MaxNodes> state{};

		auto evaluate = [&](auto&& self, std::size_t index) -> bool {
			const Node& node = graph.nodes[index];
			if (state[index] == 2)
				return true;
			if (state[index] == 1)
				return fail(Error::Cycle, node.id);
			state[index] = 1;
			std::array<Value, 3> args{};
			for (int k = 0; k < Arity(node.op); ++k)
			{
				const auto input = find(node.inputs[k]);
				if (input == missing)
					return fail(Error::MissingInput, node.id);
				if (!self(self, input))
					return false;
				args[k] = values[input];
			}

			Value out;
			if (node.op == Op::Scalar || node.op == Op::Color)
			{
				out.type = node.op == Op::Scalar ? Type::Scalar : Type::Color;
				out.data = node.constant;
			}
			else if (node.op == Op::ColorTemperature)
			{
				if (args[0].type != Type::Scalar)
					return fail(Error::TypeMismatch, node.id);
				std::array<int, 3> rgb{};
				if (!ColorTemperature::Rgb(args[0].data[0], rgb))
					return fail(Error::InvalidTemperature, node.id);
				out.type = Type::Color;
				for (int k = 0; k < 3; ++k)
					out.data[k] = double(rgb[k]) / 255.0;
			}
			else if (NoiseMath(node.op))
			{
				for (int k = 0; k < 3; ++k)
					if (args[k].type != Type::Scalar)
						return fail(Error::TypeMismatch, node.id);
				const double x = args[0].data[0], y = args[1].data[0], p = args[2].data[0];
				if (node.op == Op::FbmNoise && !(p > 0.0 && p <= 16.0))
					return fail(Error::NumericRange, node.id);
				out.type = Type::Scalar;
				out.data[0] = node.op == Op::ValueNoise ? EvalValueNoise(x, y, p) : EvalFbmNoise(x, y, p);
			}
			else if (BlendMath(node.op))
			{
				if (args[0].type != Type::Color || args[1].type != Type::Color)
					return fail(Error::TypeMismatch, node.id);
				out.type = Type::Color;
				for (int k = 0; k < 3; ++k)
				{
					const double a = args[0].data[k], b = args[1].data[k];
					if (a < 0.0 || a > 1.0 || b < 0.0 || b > 1.0)
						return fail(Error::NumericRange, node.id);
					if (node.op == Op::BlendScreen)
						out.data[k] = 1.0 - (1.0 - a) * (1.0 - b);
					else
						out.data[k] = a < 0.5 ? (2.0 * a * b) : (1.0 - 2.0 * (1.0 - a) * (1.0 - b));
					if (out.data[k] == 0.0)
						out.data[k] = 0.0;
				}
			}
			else if (HsvMath(node.op))
			{
				if (args[0].type != Type::Color || args[1].type != Type::Scalar)
					return fail(Error::TypeMismatch, node.id);
				const auto& rgb = args[0].data;
				const double amount = args[1].data[0];
				if (std::any_of(rgb.begin(), rgb.end(), [](double x) { return x < 0.0 || x > 1.0; }) ||
					(node.op == Op::HsvSaturation && amount < 0.0))
					return fail(Error::InvalidHsv, node.id);
				out.type = Type::Color;
				out.data = AdjustHsv(node.op, rgb, amount);
			}
			else if (RangeMath(node.op))
			{
				for (int k = 0; k < Arity(node.op); ++k)
					if (args[k].type != Type::Scalar)
						return fail(Error::TypeMismatch, node.id);
				const double value = args[0].data[0], low = args[1].data[0];
				if (node.op == Op::Step)
					out.data[0] = value < low ? 0.0 : 1.0;
				else
				{
					const double high = args[2].data[0];
					if (low == high)
						return fail(Error::InvalidRange, node.id);
					const double t = (low < high ? value <= low : value >= low) ? 0.0 :
						(low < high ? value >= high : value <= high) ? 1.0 : (value - low) / (high - low);
					out.data[0] = node.op == Op::Smoothstep ? t * t * (3.0 - 2.0 * t) : t;
				}
			}
			else if (ChannelMath(node.op))
			{
				if (node.op == Op::CombineRgb)
				{
					out.type = Type::Color;
					for (int k = 0; k < 3; ++k)
					{
						if (args[k].type != Type::Scalar)
							return fail(Error::TypeMismatch, node.id);
						out.data[k] = args[k].data[0];
					}
				}
				else
				{
					if (args[0].type != Type::Color)
						return fail(Error::TypeMismatch, node.id);
					out.type = Type::Scalar;
					const auto& rgb = args[0].data;
					if (node.op == Op::RgbLuma)
						out.data[0] = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
					else
						out.data[0] = rgb[node.op == Op::Red ? 0 : node.op == Op::Green ? 1 : 2];
				}
				for (double& component : out.data)
				{
					if (!Numeric(component))
						return fail(Error::NumericRange, node.id);
					if (component == 0.0)
						component = 0.0;
				}
			}
			else
			{
				out.type = args[0].type;
				if (node.op == Op::ScaleColor)
				{
					if (args[0].type != Type::Color || args[1].type != Type::Scalar)
						return fail(Error::TypeMismatch, node.id);
				}
				else if (Arity(node.op) > 1 && args[0].type != args[1].type)
					return fail(Error::TypeMismatch, node.id);
				if (node.op == Op::Mix && args[2].type != Type::Scalar)
					return fail(Error::TypeMismatch, node.id);
				const int count = out.type == Type::Color ? 3 : 1;
				for (int k = 0; k < count; ++k)
				{
					const double a = args[0].data[k], b = args[1].data[k];
					switch (node.op)
					{
					case Op::Add: out.data[k] = a + b; break;
					case Op::Subtract: out.data[k] = a - b; break;
					case Op::Multiply: out.data[k] = a * b; break;
					case Op::Divide:
						if (b == 0.0)
							return fail(Error::DivisionByZero, node.id);
						out.data[k] = a / b;
						break;
					case Op::Minimum: out.data[k] = std::min(a, b); break;
					case Op::Maximum: out.data[k] = std::max(a, b); break;
					case Op::Absolute: out.data[k] = std::abs(a); break;
					case Op::OneMinus: out.data[k] = 1.0 - a; break;
					case Op::Mix:
					{
						const double t = std::clamp(args[2].data[0], 0.0, 1.0);
						out.data[k] = (1.0 - t) * a + t * b;
						break;
					}
					case Op::Clamp01: out.data[k] = std::clamp(a, 0.0, 1.0); break;
					case Op::ScaleColor: out.data[k] = a * args[1].data[0]; break;
					case Op::Power:
						if (a < 0.0 && b != std::floor(b))
							return fail(Error::NumericRange, node.id);
						out.data[k] = std::pow(a, b);
						break;
					case Op::Sqrt:
						if (a < 0.0)
							return fail(Error::NumericRange, node.id);
						out.data[k] = std::sqrt(a);
						break;
					case Op::Sin: out.data[k] = std::sin(a); break;
					case Op::Cos: out.data[k] = std::cos(a); break;
					case Op::Fract: out.data[k] = a - std::floor(a); break;
					case Op::Floor: out.data[k] = std::floor(a); break;
					default: return fail(Error::InvalidOp, node.id);
					}
					if (!Numeric(out.data[k]))
						return fail(Error::NumericRange, node.id);
					if (out.data[k] == 0.0)
						out.data[k] = 0.0;
				}
			}
			values[index] = out;
			state[index] = 2;
			return true;
		};

		for (std::size_t i = 0; i < graph.nodes.size(); ++i)
			if (!evaluate(evaluate, i))
				return result;

		std::array<std::optional<Value>, SocketCount> outputs{};
		for (std::size_t i = 0; i < SocketCount; ++i)
		{
			const NodeId id = graph.outputs[i];
			if (!id)
				continue;
			const auto index = find(id);
			if (index == missing)
			{
				fail(Error::InvalidOutput, id);
				return result;
			}
			Value out = values[index];
			const bool isTint = i == static_cast<std::size_t>(Socket::Tint);
			if ((out.type == Type::Color) != isTint)
			{
				fail(Error::TypeMismatch, id);
				return result;
			}
			const int count = isTint ? 3 : 1;
			for (int k = 0; k < count; ++k)
			{
				out.data[k] = i == static_cast<std::size_t>(Socket::Emissive) ?
					std::max(out.data[k], 0.0) : std::clamp(out.data[k], 0.0, 1.0);
			}
			outputs[i] = out;
		}
		result.graph = std::move(graph);
		result.outputs = outputs;
		return result;
	}
}
