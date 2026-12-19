#include "tcpch.h"
#include "TomCat/Renderer/RendererAPI.h"
#include "AssetManager.h"
#include "AssetManagerInternal.h"
#include "AssetJobSystem.h"
#include "SpriteAsset.h"
#include "ShaderArtifact.h"
#include "TextureArtifact.h"

#include "TomCat/Audio/AudioEngine.h"
#include "TomCat/Module/ModuleSystem.h"
#include "TomCat/Module/ModulePackage.h"
#include "TomCat/Project/Project.h"
#include "TomCat/Renderer/Font.h"
#include "TomCat/Renderer/Shader.h"
#include "TomCat/Runtime/RuntimeCompatibility.h"
#include "TomCat/Scene/Serialization/AssetReferenceVisitor.h"
#include "TomCat/Scene/Serialization/PrefabArchiveCodec.h"
#include "TomCat/Scene/Serialization/PrefabLink.h"
#include "TomCat/Scene/Serialization/SceneArchiveCodec.h"
#include "TomCat/Scene/SceneSerializer.h"
#include "TomCat/Scripting/ScriptField.h"
#include "TomCat/Scripting/ScriptTypes.h"
#include "TomCat/Utils/FileSystemUtils.h"
#include "TomCat/Utils/PathUtils.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <new>
#include <span>
#include <sstream>
#include <type_traits>
#include <unordered_set>

#include <yaml-cpp/yaml.h>

namespace TomCat {

	using namespace AssetManagerDetail;

	namespace {

		template<typename UInt>
		bool ReadLittleEndian(std::istream& input, UInt& value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			std::array<unsigned char, sizeof(UInt)> bytes{};
			if (!input.read(reinterpret_cast<char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size())))
				return false;
			value = 0;
			for (size_t index = 0; index < bytes.size(); ++index)
				value |= static_cast<UInt>(bytes[index]) << (index * 8);
			return true;
		}
		bool ReadLittleEndianFloat(std::istream& input, float& value)
		{
			uint32_t bits = 0;
			if (!ReadLittleEndian<uint32_t>(input, bits))
				return false;
			std::memcpy(&value, &bits, sizeof(value));
			return true;
		}


		template<typename UInt>
		bool ReadLittleEndian(std::span<const uint8_t> bytes, size_t& cursor,
			UInt& value)
		{
			static_assert(std::is_unsigned_v<UInt>);
			if (cursor > bytes.size() || sizeof(UInt) > bytes.size() - cursor)
				return false;
			value = 0;
			for (size_t index = 0; index < sizeof(UInt); ++index)
				value |= static_cast<UInt>(bytes[cursor + index]) << (index * 8);
			cursor += sizeof(UInt);
			return true;
		}

		bool ReadEnvelopeString(std::span<const uint8_t> bytes, size_t& cursor,
			uint64_t length, std::string& value)
		{
			if (length > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| cursor > bytes.size() || length > bytes.size() - cursor)
				return false;
			value.assign(reinterpret_cast<const char*>(bytes.data() + cursor),
				static_cast<size_t>(length));
			cursor += static_cast<size_t>(length);
			return value.find('\0') == std::string::npos;
		}

		bool ReadEnvelopeBytes(std::span<const uint8_t> bytes, size_t& cursor,
			uint64_t length, std::vector<uint8_t>& value)
		{
			if (length > static_cast<uint64_t>((std::numeric_limits<size_t>::max)())
				|| cursor > bytes.size() || length > bytes.size() - cursor)
				return false;
			value.assign(bytes.begin() + cursor,
				bytes.begin() + cursor + static_cast<size_t>(length));
			cursor += static_cast<size_t>(length);
			return true;
		}

		bool ParseManagedEnvelope(std::span<const uint8_t> envelope,
			ManagedPackagePayload& payload, std::string& errorMessage)
		{
			payload = {};
			if (envelope.size() < kManagedEnvelopeHeaderSize
				|| !std::equal(kManagedEnvelopeMagic.begin(), kManagedEnvelopeMagic.end(),
					envelope.begin()))
			{
				errorMessage = "Managed payload envelope magic/header is invalid";
				return false;
			}
			try
			{
				size_t cursor = kManagedEnvelopeMagic.size();
				uint32_t envelopeVersion = 0;
				uint32_t frameworkLength = 0;
				uint32_t runtimeLength = 0;
				uint32_t buildLength = 0;
				uint32_t hashLength = 0;
				uint64_t manifestLength = 0;
				uint64_t assemblyLength = 0;
				uint64_t pdbLength = 0;
				if (!ReadLittleEndian(envelope, cursor, envelopeVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.NativeApiVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.ManagedApiVersion)
					|| !ReadLittleEndian(envelope, cursor, payload.ScriptManifestVersion)
					|| !ReadLittleEndian(envelope, cursor, frameworkLength)
					|| !ReadLittleEndian(envelope, cursor, runtimeLength)
					|| !ReadLittleEndian(envelope, cursor, buildLength)
					|| !ReadLittleEndian(envelope, cursor, hashLength)
					|| !ReadLittleEndian(envelope, cursor, manifestLength)
					|| !ReadLittleEndian(envelope, cursor, assemblyLength)
					|| !ReadLittleEndian(envelope, cursor, pdbLength)
					|| envelopeVersion != kManagedEnvelopeVersion
					|| cursor != kManagedEnvelopeHeaderSize
					|| frameworkLength > 64 || runtimeLength > 64
					|| buildLength > 128 || hashLength != 64
					|| manifestLength > kMaximumScriptManifestSize
					|| assemblyLength == 0
					|| assemblyLength > kMaximumManagedAssemblySize
					|| pdbLength > kMaximumManagedPdbSize
					|| !ReadEnvelopeString(envelope, cursor, frameworkLength,
						payload.TargetFramework)
					|| !ReadEnvelopeString(envelope, cursor, runtimeLength,
						payload.RuntimeIdentifier)
					|| !ReadEnvelopeString(envelope, cursor, buildLength,
						payload.BuildID)
					|| !ReadEnvelopeString(envelope, cursor, hashLength,
						payload.AssemblySHA256)
					|| !ReadEnvelopeString(envelope, cursor, manifestLength,
						payload.ScriptManifestJson)
					|| !ReadEnvelopeBytes(envelope, cursor, assemblyLength,
						payload.Assembly)
					|| !ReadEnvelopeBytes(envelope, cursor, pdbLength, payload.Pdb)
					|| cursor != envelope.size())
				{
					errorMessage = "Managed payload envelope fields or lengths are invalid";
					return false;
				}
			}
			catch (const std::exception& error)
			{
				errorMessage = std::string("Could not parse managed payload envelope: ")
					+ error.what();
				return false;
			}
			return ValidateManagedPackagePayload(payload, nullptr, errorMessage);
		}

	}

	bool AssetManager::MountCookedPackage(const std::filesystem::path& packagePath)
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("Cooked packages cannot be mounted from an asset worker thread");
			return false;
		}
		if (packagePath.empty())
			return false;
		std::ifstream input(packagePath, std::ios::binary | std::ios::ate);
		if (!input)
			return false;
		const std::streamoff packageEnd = input.tellg();
		if (packageEnd < static_cast<std::streamoff>(
			RuntimeCompatibility::TcpakBaseHeaderSize))
			return false;
		const uint64_t packageSize = static_cast<uint64_t>(packageEnd);
		input.seekg(0, std::ios::beg);

		std::array<char, RuntimeCompatibility::TcpakMagic.size()> magic{};
		uint32_t version = 0;
		uint32_t headerSize = 0;
		uint64_t entryCount = 0;
		uint64_t rawEntrySceneHandle = 0;
		uint64_t buildSceneCount = 0;
		if (!input.read(magic.data(), static_cast<std::streamsize>(magic.size())) ||
			magic != RuntimeCompatibility::TcpakMagic ||
			!ReadLittleEndian<uint32_t>(input, version) ||
			!RuntimeCompatibility::IsSupportedTcpakVersion(version) ||
			!ReadLittleEndian<uint32_t>(input, headerSize) ||
			!ReadLittleEndian<uint64_t>(input, entryCount) ||
			!ReadLittleEndian<uint64_t>(input, rawEntrySceneHandle) ||
			!ReadLittleEndian<uint64_t>(input, buildSceneCount))
			return false;
		Physics2DSettings mountedPhysicsSettings;
		for (uint16_t& mask : mountedPhysicsSettings.CollisionMasks)
		{
			if (!ReadLittleEndian<uint16_t>(input, mask))
				return false;
		}
		if (!ReadLittleEndianFloat(input, mountedPhysicsSettings.GravityX)
			|| !ReadLittleEndianFloat(input, mountedPhysicsSettings.GravityY)
			|| !ReadLittleEndianFloat(input, mountedPhysicsSettings.FixedTimestep)
			|| !std::isfinite(mountedPhysicsSettings.GravityX)
			|| !std::isfinite(mountedPhysicsSettings.GravityY)
			|| !std::isfinite(mountedPhysicsSettings.FixedTimestep)
			|| mountedPhysicsSettings.FixedTimestep < Physics2DMinimumFixedTimestep
			|| mountedPhysicsSettings.FixedTimestep > Physics2DMaximumFixedTimestep)
			return false;
		PlayerSettings mountedPlayerSettings;
		uint64_t bootManifestBytes = 0;
		{
			uint32_t manifestSchema = 0;
			uint32_t rawWindowMode = 0;
			uint64_t rawIcon = 0;
			uint32_t playerFlags = 0;
			std::array<uint32_t, 6> stringLengths{};
			if (!ReadLittleEndian<uint32_t>(input, manifestSchema)
				|| manifestSchema != RuntimeCompatibility::BootManifestSchemaVersion
				|| !ReadLittleEndian<uint32_t>(input, rawWindowMode)
				|| !ReadLittleEndian<uint32_t>(input, mountedPlayerSettings.Width)
				|| !ReadLittleEndian<uint32_t>(input, mountedPlayerSettings.Height)
				|| !ReadLittleEndian<uint64_t>(input, rawIcon)
				|| !ReadLittleEndian<uint32_t>(input, playerFlags))
				return false;
			for (uint32_t& length : stringLengths)
			{
				if (!ReadLittleEndian<uint32_t>(input, length)
					|| length > RuntimeCompatibility::MaximumBootManifestStringBytes
					|| !CheckedAdd(bootManifestBytes, length, bootManifestBytes))
					return false;
			}
			if (bootManifestBytes > RuntimeCompatibility::MaximumBootManifestBytes
				|| rawWindowMode > static_cast<uint32_t>(
					PlayerWindowMode::MaximizedWindow)
				|| (playerFlags & 12U) == 12U || (playerFlags & ~63U) != 0)
				return false;

			std::array<std::string*, 6> strings = {
				&mountedPlayerSettings.ProductName,
				&mountedPlayerSettings.CompanyName,
				&mountedPlayerSettings.Version,
				nullptr, nullptr, nullptr
			};
			std::array<std::string, 3> directoryStrings;
			strings[3] = &directoryStrings[0];
			strings[4] = &directoryStrings[1];
			strings[5] = &directoryStrings[2];
			try
			{
				for (size_t index = 0; index < strings.size(); ++index)
				{
					strings[index]->resize(stringLengths[index]);
					if (stringLengths[index] != 0
						&& !input.read(strings[index]->data(),
							static_cast<std::streamsize>(stringLengths[index])))
						return false;
				}
			}
			catch (const std::exception&)
			{
				return false;
			}
			mountedPlayerSettings.Icon = AssetHandle(rawIcon);
			mountedPlayerSettings.WindowMode =
				static_cast<PlayerWindowMode>(rawWindowMode);
			mountedPlayerSettings.DefaultIsNativeResolution = (playerFlags & 4U) != 0 ||
				(mountedPlayerSettings.WindowMode == PlayerWindowMode::Borderless && !(playerFlags & 8U));
			mountedPlayerSettings.Resizable = (playerFlags & 1U) != 0;
			mountedPlayerSettings.VSync = (playerFlags & 2U) != 0;
			mountedPlayerSettings.RenderQuality = int((playerFlags >> 4) & 3U);
			mountedPlayerSettings.SaveDirectory = UTF8ToPath(directoryStrings[0]);
			mountedPlayerSettings.LogDirectory = UTF8ToPath(directoryStrings[1]);
			mountedPlayerSettings.CrashDirectory = UTF8ToPath(directoryStrings[2]);
			std::string playerSettingsError;
			if (!NormalizeAndValidatePlayerSettings(mountedPlayerSettings,
				playerSettingsError))
				return false;
		}
		uint64_t buildSceneBytes = 0;
		uint64_t expectedHeaderSize = 0;
		const uint64_t baseHeaderSize =
			RuntimeCompatibility::TcpakBaseHeaderSize;
		if (buildSceneCount > RuntimeCompatibility::MaximumBuildSceneCount
			|| !CheckedMultiply(buildSceneCount,
				static_cast<uint64_t>(sizeof(uint64_t)), buildSceneBytes)
			|| !CheckedAdd(baseHeaderSize, bootManifestBytes, expectedHeaderSize)
			|| !CheckedAdd(expectedHeaderSize, buildSceneBytes, expectedHeaderSize)
			|| expectedHeaderSize != headerSize || headerSize > packageSize
			|| buildSceneCount > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
			return false;
		if (!IsSymmetricCollisionMatrix(mountedPhysicsSettings))
			return false;

		std::vector<AssetHandle> buildSceneHandles;
		std::unordered_set<uint64_t> uniqueBuildSceneHandles;
		try
		{
			buildSceneHandles.reserve(static_cast<size_t>(buildSceneCount));
			uniqueBuildSceneHandles.reserve(static_cast<size_t>(buildSceneCount));
		}
		catch (const std::exception&)
		{
			return false;
		}
		for (uint64_t index = 0; index < buildSceneCount; ++index)
		{
			uint64_t rawHandle = 0;
			if (!ReadLittleEndian<uint64_t>(input, rawHandle) || rawHandle == 0
				|| rawHandle == kManagedPayloadHandle
				|| !uniqueBuildSceneHandles.emplace(rawHandle).second)
				return false;
			buildSceneHandles.emplace_back(rawHandle);
		}
		const bool hasEntryScene = rawEntrySceneHandle != 0;
		if (hasEntryScene != !buildSceneHandles.empty()
			|| (hasEntryScene && uniqueBuildSceneHandles.find(rawEntrySceneHandle)
				== uniqueBuildSceneHandles.end()))
			return false;

		uint64_t indexSize = 0;
		uint64_t dataStart = 0;
		const uint64_t entrySize =
			RuntimeCompatibility::TcpakEntrySize;
		constexpr bool hasEntryDigests = true;
		if (!CheckedMultiply(entryCount, entrySize, indexSize) ||
			!CheckedAdd(headerSize, indexSize, dataStart) || dataStart > packageSize ||
			entryCount > static_cast<uint64_t>((std::numeric_limits<size_t>::max)()))
			return false;

		input.seekg(static_cast<std::streamoff>(headerSize), std::ios::beg);
		if (!input)
			return false;

		std::unordered_map<AssetHandle, CookedEntry> entries;
		std::optional<CookedEntry> managedEnvelopeEntry;
		std::optional<CookedEntry> moduleEnvelopeEntry;
		std::optional<CookedEntry> physics3DSettingsEntry;
		// The physics payload version lives in the entry tag: "TP31" predates
		// the 3D capacity knobs and keeps the platform defaults.
		bool physics3DSettingsPayloadV2 = false;
		std::vector<std::pair<uint64_t, uint64_t>> occupiedRanges;
		try
		{
			entries.reserve(static_cast<size_t>(entryCount));
			occupiedRanges.reserve(static_cast<size_t>(entryCount));
		}
		catch (const std::exception&)
		{
			return false;
		}

		for (uint64_t index = 0; index < entryCount; ++index)
		{
			uint64_t rawHandle = 0;
			uint16_t rawType = 0;
			uint16_t flags = 0;
			uint32_t reserved = 0;
			uint64_t offset = 0;
			uint64_t size = 0;
			std::array<uint8_t, 32> digest{};
			if (!ReadLittleEndian<uint64_t>(input, rawHandle) ||
				!ReadLittleEndian<uint16_t>(input, rawType) ||
				!ReadLittleEndian<uint16_t>(input, flags) ||
				!ReadLittleEndian<uint32_t>(input, reserved) ||
				!ReadLittleEndian<uint64_t>(input, offset) ||
				!ReadLittleEndian<uint64_t>(input, size))
				return false;
			if (!input.read(reinterpret_cast<char*>(digest.data()),
					static_cast<std::streamsize>(digest.size())))
				return false;

			if (offset < dataStart || offset > packageSize
				|| size > packageSize - offset)
				return false;

			if (rawHandle == ModulePackage::Handle)
			{
				if (moduleEnvelopeEntry || rawType != static_cast<uint16_t>(AssetType::None)
					|| flags != ModulePackage::EntryFlag || reserved != ModulePackage::EntryTag
					|| size == 0 || size > ModulePackage::MaximumBytes) return false;
				CookedEntry entry; entry.Offset = offset; entry.Size = size;
				entry.SHA256Digest = digest; entry.HasSHA256Digest = hasEntryDigests;
				moduleEnvelopeEntry = entry;
			}
			else if (rawHandle == kPhysics3DSettingsHandle)
			{
				const bool v1 = reserved == kPhysics3DSettingsEntryTagV1
					&& size == kPhysics3DSettingsPayloadBytesV1;
				const bool v2 = reserved == kPhysics3DSettingsEntryTag
					&& size == kPhysics3DSettingsPayloadBytes;
				if (physics3DSettingsEntry || rawType != static_cast<uint16_t>(AssetType::None)
					|| flags != kPhysics3DSettingsEntryFlag || (!v1 && !v2))
					return false;
				physics3DSettingsPayloadV2 = v2;
				CookedEntry entry;
				entry.Offset = offset;
				entry.Size = size;
				entry.SHA256Digest = digest;
				entry.HasSHA256Digest = hasEntryDigests;
				physics3DSettingsEntry = entry;
			}
			else if (rawHandle == kManagedPayloadHandle)
			{
				if (managedEnvelopeEntry
					|| rawType != static_cast<uint16_t>(AssetType::None)
					|| flags != kManagedPayloadEntryFlag
					|| reserved != kManagedPayloadEntryTag || size == 0)
					return false;
				CookedEntry managedEntry;
				managedEntry.Offset = offset;
				managedEntry.Size = size;
				managedEntry.SHA256Digest = digest;
				managedEntry.HasSHA256Digest = hasEntryDigests;
				managedEnvelopeEntry = managedEntry;
			}
			else
			{
				if (rawHandle == 0
					|| rawType == static_cast<uint16_t>(AssetType::None)
					|| rawType > static_cast<uint16_t>(AssetType::AnimationMontage)
					|| flags != 0 || reserved != 0)
					return false;
				const AssetHandle handle(rawHandle);
				CookedEntry cookedEntry;
				cookedEntry.Type = static_cast<AssetType>(rawType);
				cookedEntry.Offset = offset;
				cookedEntry.Size = size;
				cookedEntry.SHA256Digest = digest;
				cookedEntry.HasSHA256Digest = hasEntryDigests;
				if (!entries.emplace(handle, cookedEntry).second)
					return false;
			}
			if (size != 0)
				occupiedRanges.emplace_back(offset, offset + size);
		}

		std::sort(occupiedRanges.begin(), occupiedRanges.end());
		for (size_t index = 1; index < occupiedRanges.size(); ++index)
		{
			if (occupiedRanges[index].first < occupiedRanges[index - 1].second)
				return false;
		}

		auto verifyEntryDigest = [&](uint64_t rawHandle,
			const CookedEntry& entry)
		{
			if (!entry.HasSHA256Digest)
				return true;
			std::array<uint8_t, 32> actualDigest{};
			if (!ComputeStreamRangeSHA256(input, entry.Offset, entry.Size,
				actualDigest) || actualDigest != entry.SHA256Digest)
			{
				TC_Core_Error("Rejected tcpak asset {0}: payload SHA-256 does "
					"not match its index entry", rawHandle);
				return false;
			}
			return true;
		};
		std::vector<std::pair<uint64_t, CookedEntry>> digestEntries;
		try
		{
			digestEntries.reserve(entries.size()
				+ (managedEnvelopeEntry ? 1ULL : 0ULL));
			for (const auto& [handle, entry] : entries)
				digestEntries.emplace_back(static_cast<uint64_t>(handle), entry);
			if (managedEnvelopeEntry)
				digestEntries.emplace_back(kManagedPayloadHandle,
					*managedEnvelopeEntry);
			if (moduleEnvelopeEntry)
				digestEntries.emplace_back(ModulePackage::Handle, *moduleEnvelopeEntry);
			if (physics3DSettingsEntry)
				digestEntries.emplace_back(kPhysics3DSettingsHandle, *physics3DSettingsEntry);
		}
		catch (const std::exception&)
		{
			return false;
		}
		std::sort(digestEntries.begin(), digestEntries.end(),
			[](const auto& left, const auto& right)
			{
				return left.second.Offset < right.second.Offset;
			});
		for (const auto& [rawHandle, entry] : digestEntries)
		{
			if (!verifyEntryDigest(rawHandle, entry))
				return false;
		}
		for (AssetHandle buildSceneHandle : buildSceneHandles)
		{
			const auto scene = entries.find(buildSceneHandle);
			if (scene == entries.end() || scene->second.Type != AssetType::Scene)
				return false;
		}
		if (static_cast<uint64_t>(mountedPlayerSettings.Icon) != 0)
		{
			const auto icon = entries.find(mountedPlayerSettings.Icon);
			if (icon == entries.end() || icon->second.Type != AssetType::Texture2D)
				return false;
		}

		std::optional<ManagedPackagePayload> mountedManagedPayload;
		std::string validationError;
		std::vector<uint8_t> mountedModulePayload;
		if (moduleEnvelopeEntry && (!ReadStreamRange(input, moduleEnvelopeEntry->Offset,
			moduleEnvelopeEntry->Size, mountedModulePayload)
			|| ComputeSHA256Digest(mountedModulePayload) != moduleEnvelopeEntry->SHA256Digest
			|| !ModulePackage::Validate(mountedModulePayload, validationError)))
		{ TC_Core_Error("Rejected native module payload: {0}", validationError); return false; }
		Physics3DSettings mountedPhysics3DSettings{};
		if (physics3DSettingsEntry)
		{
			std::vector<uint8_t> p3dBytes;
			const size_t expectedPhysicsBytes = physics3DSettingsPayloadV2
				? kPhysics3DSettingsPayloadBytes : kPhysics3DSettingsPayloadBytesV1;
			if (!ReadStreamRange(input, physics3DSettingsEntry->Offset,
				physics3DSettingsEntry->Size, p3dBytes)
				|| p3dBytes.size() != expectedPhysicsBytes
				|| (physics3DSettingsEntry->HasSHA256Digest
					&& ComputeSHA256Digest(p3dBytes) != physics3DSettingsEntry->SHA256Digest))
				return false;
			auto readU16 = [&](size_t off) -> uint16_t {
				return static_cast<uint16_t>(p3dBytes[off])
					| (static_cast<uint16_t>(p3dBytes[off + 1]) << 8);
			};
			auto readU32 = [&](size_t off) -> uint32_t {
				return static_cast<uint32_t>(p3dBytes[off])
					| (static_cast<uint32_t>(p3dBytes[off + 1]) << 8)
					| (static_cast<uint32_t>(p3dBytes[off + 2]) << 16)
					| (static_cast<uint32_t>(p3dBytes[off + 3]) << 24);
			};
			auto readF32 = [&](size_t off) -> float {
				uint32_t bits = readU32(off);
				float f = 0.0f;
				std::memcpy(&f, &bits, sizeof(f));
				return f;
			};
			for (size_t i = 0; i < mountedPhysics3DSettings.LayerCollisionMasks.size(); ++i)
				mountedPhysics3DSettings.LayerCollisionMasks[i] = readU16(i * 2);
			for (size_t a = 0; a < mountedPhysics3DSettings.LayerCollisionMasks.size(); ++a)
			{
				for (size_t b = a; b < mountedPhysics3DSettings.LayerCollisionMasks.size(); ++b)
				{
					const bool ab = (mountedPhysics3DSettings.LayerCollisionMasks[a] & (1u << b)) != 0;
					const bool ba = (mountedPhysics3DSettings.LayerCollisionMasks[b] & (1u << a)) != 0;
					if (ab != ba) return false;
				}
			}
			mountedPhysics3DSettings.Gravity.x = readF32(32);
			mountedPhysics3DSettings.Gravity.y = readF32(36);
			mountedPhysics3DSettings.Gravity.z = readF32(40);
			mountedPhysics3DSettings.FixedTimestep = readF32(44);
			const int32_t collisionSteps = static_cast<int32_t>(readU32(48));
			if (!std::isfinite(mountedPhysics3DSettings.Gravity.x)
				|| !std::isfinite(mountedPhysics3DSettings.Gravity.y)
				|| !std::isfinite(mountedPhysics3DSettings.Gravity.z)
				|| !std::isfinite(mountedPhysics3DSettings.FixedTimestep)
				|| mountedPhysics3DSettings.FixedTimestep < Physics2DMinimumFixedTimestep
				|| mountedPhysics3DSettings.FixedTimestep > Physics2DMaximumFixedTimestep
				|| collisionSteps < 1 || collisionSteps > 8)
				return false;
			mountedPhysics3DSettings.CollisionSteps = collisionSteps;
			if (physics3DSettingsPayloadV2)
			{
				mountedPhysics3DSettings.WorkerThreads = static_cast<int32_t>(readU32(52));
				mountedPhysics3DSettings.MaxBodies = readU32(56);
				mountedPhysics3DSettings.MaxBodyPairs = readU32(60);
				mountedPhysics3DSettings.MaxContactConstraints = readU32(64);
				if (mountedPhysics3DSettings.WorkerThreads < 0
					|| mountedPhysics3DSettings.WorkerThreads > Physics3DMaximumWorkerThreads
					|| mountedPhysics3DSettings.MaxBodies > Physics3DMaximumBodies
					|| mountedPhysics3DSettings.MaxBodyPairs > Physics3DMaximumBodyPairs
					|| mountedPhysics3DSettings.MaxContactConstraints > Physics3DMaximumContactConstraints)
					return false;
			}
		}
		if (managedEnvelopeEntry)
		{
			std::vector<uint8_t> envelope;
			if (!ReadStreamRange(input, managedEnvelopeEntry->Offset,
				managedEnvelopeEntry->Size, envelope))
				return false;
			if (managedEnvelopeEntry->HasSHA256Digest
				&& ComputeSHA256Digest(envelope)
					!= managedEnvelopeEntry->SHA256Digest)
			{
				TC_Core_Error(
					"Rejected managed tcpak payload: SHA-256 changed during mount");
				return false;
			}
			ManagedPackagePayload parsed;
			if (!ParseManagedEnvelope(envelope, parsed, validationError))
			{
				TC_Core_Error("Rejected managed tcpak payload: {0}", validationError);
				return false;
			}
			mountedManagedPayload = std::move(parsed);
		}

		bool hasCSharpScripts = false;
		std::unordered_set<uint64_t> referencedScriptHandles;
		for (const auto& [handle, entry] : entries)
		{
			(void)handle;
			if (entry.Type != AssetType::Scene && entry.Type != AssetType::Prefab)
				continue;
			std::vector<uint8_t> archiveBytes;
			if (!ReadStreamRange(input, entry.Offset, entry.Size, archiveBytes))
				return false;
			if (entry.HasSHA256Digest
				&& ComputeSHA256Digest(archiveBytes) != entry.SHA256Digest)
			{
				TC_Core_Error("Rejected cooked archive asset {0}: SHA-256 "
					"changed during mount", static_cast<uint64_t>(handle));
				return false;
			}
			const bool formatValid = entry.Type == AssetType::Scene
				? SceneSerializer::ValidateCurrentFormat(archiveBytes, packagePath)
				: PrefabArchiveCodec::ValidateCurrentFormat(archiveBytes, packagePath);
			if (!formatValid)
				return false;
			try
			{
				const std::string serialized(archiveBytes.begin(), archiveBytes.end());
				const YAML::Node root = YAML::Load(serialized);
				const uint32_t expectedSchema = entry.Type == AssetType::Scene
					? SceneSerializer::CurrentSchemaVersion
					: PrefabArchiveCodec::CurrentSchemaVersion;
				if (root["SchemaVersion"].as<uint32_t>() != expectedSchema)
					return false;
				const auto validateReference =
					[&](const SerializedAssetReference& reference)
					{
						const uint64_t rawHandle = static_cast<uint64_t>(reference.Handle);
						if (reference.Kind == SerializedAssetReferenceKind::CSharpScript)
						{
							hasCSharpScripts = true;
							if (rawHandle == 0 || rawHandle == kManagedPayloadHandle)
							{
								validationError = "Cooked archive property "
									+ reference.PropertyPath
									+ " contains an invalid ScriptHandle";
								return false;
							}
							referencedScriptHandles.emplace(rawHandle);
							return true;
						}
						if (rawHandle == 0)
							return true;
						const auto referenced = entries.find(reference.Handle);
						if (referenced == entries.end()
							|| (reference.ExpectedType != AssetType::None
								&& referenced->second.Type != reference.ExpectedType))
						{
							validationError = "Cooked archive property "
								+ reference.PropertyPath
								+ " references a missing or incorrectly typed package asset "
								+ std::to_string(rawHandle);
							return false;
						}
						return true;
					};
				const bool referencesValid = entry.Type == AssetType::Scene
					? AssetReferenceVisitor::VisitScene(root, validateReference,
						validationError)
					: AssetReferenceVisitor::VisitPrefab(root, validateReference,
						validationError);
				if (!referencesValid)
				{
					TC_Core_Error("Rejected cooked archive asset references: {0}",
						validationError);
					return false;
				}
			}
			catch (const std::exception&)
			{
				return false;
			}
		}
		if (hasCSharpScripts && !mountedManagedPayload)
		{
			TC_Core_Error("Rejected tcpak: an archive has CSharpScripts but no managed payload");
			return false;
		}
		if (mountedManagedPayload
			&& !ValidateManagedPackagePayload(*mountedManagedPayload,
				&referencedScriptHandles, validationError))
		{
			TC_Core_Error("Rejected managed tcpak references: {0}", validationError);
			return false;
		}

		if (!StopAndWaitForAsyncLoads())
			return false;
		++m_ProjectGeneration;
		InvalidateAllRuntimeResources("MountCookedPackage");
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream = std::move(input);
			m_CookedPackageStream.clear();
		}
		m_CookedEntries = std::move(entries);
		m_CookedPackagePath = AbsoluteLexical(packagePath);
		m_CookedPackageSize = packageSize;
		m_CookedPackageVersion = version;
		m_CookedEntrySceneHandle = AssetHandle(rawEntrySceneHandle);
		m_CookedBuildSceneHandles = std::move(buildSceneHandles);
		m_CookedPhysics2DSettings = mountedPhysicsSettings;
		m_CookedPhysics3DSettings = mountedPhysics3DSettings;
		m_CookedPlayerSettings = std::move(mountedPlayerSettings);
		m_CookedManagedPayload = std::move(mountedManagedPayload);
		m_CookedModulePayload = std::move(mountedModulePayload);
		EnableAsyncLoads();
		return true;
	}

	void AssetManager::UnmountCookedPackage()
	{
		if (AssetJobSystem::Get().IsWorkerThread())
		{
			TC_Core_Error("Cooked packages cannot be unmounted from an asset worker thread");
			return;
		}
		if (!IsCookedPackageMounted())
			return;
		if (!StopAndWaitForAsyncLoads())
			return;
		++m_ProjectGeneration;
		InvalidateAllRuntimeResources("UnmountCookedPackage");
		{
			std::lock_guard<std::mutex> lock(m_CookedPackageMutex);
			m_CookedPackageStream.close();
			m_CookedPackageStream.clear();
		}
		m_CookedEntries.clear();
		m_CookedPackagePath.clear();
		m_CookedPackageSize = 0;
		m_CookedPackageVersion = 0;
		m_CookedEntrySceneHandle = AssetHandle(0);
		m_CookedBuildSceneHandles.clear();
		m_CookedPhysics2DSettings = Physics2DSettings{};
		m_CookedPhysics3DSettings = Physics3DSettings{};
		m_CookedPlayerSettings = PlayerSettings{};
		m_CookedManagedPayload.reset();
		m_CookedModulePayload.clear();
		if (m_RegistryInitialized)
			EnableAsyncLoads();
	}

}
