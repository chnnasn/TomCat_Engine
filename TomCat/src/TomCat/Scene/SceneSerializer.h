#pragma once
#include "Scene.h"
#include "TomCat/Core/FrameTask.h"
namespace YAML { class Node; }
#include "TomCat/Asset/Asset.h"
#include "TomCat/Core/Version.h"

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TomCat {

	class SceneSerializer
	{
	public:
		static constexpr uint32_t CurrentSchemaVersion = Version::SceneFormatCurrent;
		static constexpr uint32_t OldestSupportedSchemaVersion = Version::SceneFormatOldest;

		SceneSerializer(const Ref<Scene>& scene);

		bool Serialize(const std::filesystem::path& filepath);
		// Internal document hooks used by SceneArchiveCodec. They preserve the
		// serializer's single canonical component schema while allowing Prefabs to
		// validate through an in-memory synthetic Scene document.
		bool SerializeDocument(std::string& document, std::string& error) const;

		// Editor history encoding. Each entity is emitted as its own YAML block and
		// kept in `cache`; only entities in `dirtyEntities` (all of them when null,
		// or when the cache belongs to another Scene) are emitted again, and the
		// document is assembled from the cached blocks. The result decodes with
		// DeserializeDocument but is not byte-identical to SerializeDocument, so
		// every archive compared within one history must use this encoder.
		struct EntityDocumentCache
		{
			// Weak so a later Scene allocated at the same address never matches.
			std::weak_ptr<Scene> Owner;
			std::unordered_map<UUID, std::string> Blocks;
			uint64_t BlocksEncoded = 0;
		};
		bool SerializeDocumentCached(std::string& document, std::string& error,
			EntityDocumentCache& cache,
			const std::unordered_set<UUID>* dirtyEntities) const;
		bool DeserializeDocument(const std::vector<uint8_t>& bytes,
			const std::filesystem::path& diagnosticPath, bool resolveAssets);

		bool Deserialize(const std::filesystem::path& filepath);
        static FrameTask DecodeIncrementally(Ref<Scene> target, YAML::Node data,
            std::filesystem::path diagnosticPath, bool resolveAssets);
		// Parses and validates the complete current scene schema without resolving
		// runtime resources. Cook uses this to reject malformed source scenes before
		// publishing a package.
		static bool ValidateCurrentFormat(const std::filesystem::path& filepath);
		static bool ValidateCurrentFormat(const std::vector<uint8_t>& bytes,
			const std::filesystem::path& diagnosticPath);
		// Runtime path: deserialize a Scene entry directly from the currently
		// mounted cooked package. No source path or extracted temporary file is used.
		bool Deserialize(AssetHandle handle);

	private:
		void ValidateForSerialization() const;
		bool DeserializeStream(std::istream& input,
			const std::filesystem::path& diagnosticPath, bool resolveAssets);

		Ref<Scene> m_Scene;
	};

}
