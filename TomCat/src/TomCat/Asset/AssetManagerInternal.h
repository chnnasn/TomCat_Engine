#pragma once

// Private helpers shared by the AssetManager*.cpp translation units.
// Not part of the public asset API; include only from those files.

#include "AssetManager.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <istream>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	namespace AssetManagerDetail {

		constexpr size_t kCopyBufferSize = 64 * 1024;
		constexpr uint64_t kManagedPayloadHandle =
			(std::numeric_limits<uint64_t>::max)();
		constexpr uint16_t kManagedPayloadEntryFlag = 1;
		constexpr uint32_t kManagedPayloadEntryTag = 0x31444d54; // "TMD1"
		constexpr uint64_t kPhysics3DSettingsHandle =
			(std::numeric_limits<uint64_t>::max)() - 2ULL;
		constexpr uint16_t kPhysics3DSettingsEntryFlag = 4;
		// The physics settings payload carries its own version in the entry tag.
		// "TP31" holds the gravity, timestep, collision steps and layer masks;
		// "TP32" adds the 3D capacity knobs. A "TP31" payload still loads and
		// keeps the platform capacity defaults, so the container version does
		// not have to change for the new knobs.
		constexpr uint32_t kPhysics3DSettingsEntryTag = 0x32335054; // "TP32"
		constexpr uint32_t kPhysics3DSettingsEntryTagV1 = 0x31335054; // "TP31"
		constexpr size_t kPhysics3DSettingsPayloadBytes = 68;
		constexpr size_t kPhysics3DSettingsPayloadBytesV1 = 52;
		constexpr std::array<char, 8> kManagedEnvelopeMagic = {
			'T', 'C', 'M', 'A', 'N', '0', '0', '1' };
		constexpr uint32_t kManagedEnvelopeVersion = 1;
		constexpr uint64_t kManagedEnvelopeHeaderSize = 64;
		constexpr uint64_t kMaximumManagedAssemblySize = 512ULL * 1024ULL * 1024ULL;
		constexpr uint64_t kMaximumManagedPdbSize = 512ULL * 1024ULL * 1024ULL;
		constexpr uint64_t kMaximumScriptManifestSize = 16ULL * 1024ULL * 1024ULL;
		constexpr std::string_view kManagedTargetFramework = "net10.0";
		constexpr std::string_view kManagedRuntimeIdentifier = "portable";

		std::array<uint8_t, 32> ComputeSHA256Digest(
			std::span<const uint8_t> bytes);

		std::string SHA256ToString(const std::array<uint8_t, 32>& digest);

		std::string ComputeSHA256(std::span<const uint8_t> bytes);

		bool HasExactFields(const YAML::Node& node,
			std::initializer_list<std::string_view> required,
			std::initializer_list<std::string_view> optional,
			std::string_view context, std::string& errorMessage);

		bool IsLowerHex(std::string_view value, size_t length);

		bool IsSafeBuildID(std::string_view value);

		bool ExtractEmbeddedScriptManifest(std::span<const uint8_t> assembly,
			std::string& manifestJson, std::string& errorMessage);

		bool ValidateScriptManifest(std::string_view json,
			std::unordered_set<uint64_t>& scriptHandles, std::string& errorMessage);

		bool IsSymmetricCollisionMatrix(const Physics2DSettings& settings);

		bool CheckedAdd(uint64_t left, uint64_t right, uint64_t& result);

		bool CheckedMultiply(uint64_t left, uint64_t right, uint64_t& result);

		std::filesystem::path AbsoluteLexical(const std::filesystem::path& path);

		bool ReadWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes);

		bool ReadStreamRange(std::istream& input, uint64_t offset, uint64_t size,
			std::vector<uint8_t>& bytes);

		bool ComputeStreamRangeSHA256(std::istream& input, uint64_t offset,
			uint64_t size, std::array<uint8_t, 32>& digest);

		bool ValidateManagedPackagePayload(const ManagedPackagePayload& payload,
			const std::unordered_set<uint64_t>* requiredScriptHandles,
			std::string& errorMessage);

		bool IsCurrentAsset(AssetDatabase& database,
			const AssetMetadata& metadata, AssetType expectedType);

	}

}
