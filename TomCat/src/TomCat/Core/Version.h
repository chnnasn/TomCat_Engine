#pragma once

#include <cstdint>
#include <string_view>

namespace TomCat::Version {

	// This is the single checked-in source for product, persistent format, and
	// runtime compatibility versions. Native code and release scripts consume it.
	inline constexpr std::string_view ProductVersion = "0.7.0";
	inline constexpr std::string_view EngineBuildID = "TomCat-0.7.0";

	// Read and write only current formats; minimum fields are retained for product-info consumers.
	// The "oldest" values are the lower bound of the window the readers enforce,
	// so the declared bounds and the accepted range cannot drift apart. They
	// currently equal the current format because no older format has a reader;
	// widening one means implementing that reader first.
	inline constexpr uint32_t ProjectFormatOldest = 4;
	inline constexpr uint32_t ProjectFormatCurrent = 4;
	inline constexpr uint32_t SceneFormatOldest = 11;
	inline constexpr uint32_t SceneFormatCurrent = 11;
	inline constexpr uint32_t PrefabFormatCurrent = 1;

	inline constexpr uint32_t TcpakFormatOldest = 9;
	inline constexpr uint32_t TcpakFormatCurrent = 9;
	// V2 templates can load desktop shader bundles for automatic GL fallback.
	inline constexpr uint32_t PlayerTemplateFormatCurrent = 2;
	inline constexpr uint32_t SaveFormatCurrent = 1;
	inline constexpr uint32_t PlayerAbiCurrent = 1;
	inline constexpr uint32_t NativeApiCurrent = 1;
	inline constexpr uint32_t ManagedApiCurrent = 6;
	inline constexpr uint32_t ScriptManifestCurrent = 1;
	// Removing ComponentDescriptor's migration callbacks changes the native
	// descriptor layout passed across the module boundary. Rebuild modules.
	inline constexpr uint32_t ModuleAbiCurrent = 2;

	static_assert(ProjectFormatOldest <= ProjectFormatCurrent);
	static_assert(SceneFormatOldest <= SceneFormatCurrent);
	static_assert(TcpakFormatOldest <= TcpakFormatCurrent);

}
