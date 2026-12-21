#pragma once

#include <ekit/world.hpp>
#include <limits>
#include <memory>
#include <tuple>
#include <typeinfo>
#include <unordered_map>
#include <vector>

namespace TomCat {

// Component storage and lifetime are owned exclusively by ekit. The wrapper
// lets existing components (including module types) stay independent of ekit.
class SceneWorld {
    template<class T> struct Slot {
        using IsEkitComponent = void;
        T value;
        template<class... A> explicit Slot(A&&... args) : value(std::forward<A>(args)...) {}
    };
    template<class T> using Storage = Slot<std::remove_const_t<T>>;
    std::unique_ptr<ekit::World> world = std::make_unique<ekit::World>();
    std::vector<ekit::Entity> picks;
    std::unordered_map<ekit::Entity, int> ids;
    std::unordered_map<const void*, ekit::EventSubscription> subscriptions;

    // Header-only template statics are local to each DLL. Resolve IDs in the
    // host, including when a module first queries a built-in component.
    static ekit::ComponentTypeId ResolveType(const char* name);
    decltype(&ResolveType) resolve = &ResolveType;
    template<class T> void bindType() const {
        auto& slot = ekit::detail::ComponentTypeIdSlot<Storage<T>>();
        if (slot.load(std::memory_order_acquire) == ekit::kInvalidComponentTypeId)
            slot.store(resolve(typeid(Storage<T>).name()), std::memory_order_release);
    }

    template<class T> void ensure() {
        bindType<T>();
        if (!world->IsComponentRegistered<Storage<T>>())
            world->RegisterSparseComponent<Storage<T>>();
    }

    // A Scene disconnects before adopting a parsed world, then reconnects.
    // There is one scene listener per component and event kind.
    template<class T, int Kind> struct Signal {
        SceneWorld& owner;
        template<auto Method> static inline char key;
        template<auto Method, class S> void disconnect(S*) {
            auto node = owner.subscriptions.extract(&key<Method>);
            if (!node.empty()) node.mapped().Unsubscribe();
        }
        template<auto Method, class S> void connect(S* scene) {
            disconnect<Method>(scene);
            owner.ensure<T>();
            auto& sub = owner.subscriptions[&key<Method>];
            auto listener = [registry = &owner, scene](ekit::Entity e) { (scene->*Method)(*registry, e); };
            if constexpr (Kind == 0) sub = owner.world->OnConstruct<Storage<T>>(listener);
            if constexpr (Kind == 1) sub = owner.world->OnUpdate<Storage<T>>(listener);
            if constexpr (Kind == 2) sub = owner.world->OnDestroy<Storage<T>>(listener);
        }
    };

public:
    template<class T> T& resource() {
        struct Resource { using IsEkitResource = void; T value{}; };
        if (auto* current = world->TryGetResource<Resource>()) return current->value;
        return world->RegisterResource<Resource>().value;
    }
    template<class T> auto on_construct() { return Signal<T, 0>{*this}; }
    template<class T> auto on_update() { return Signal<T, 1>{*this}; }
    template<class T> auto on_destroy() { return Signal<T, 2>{*this}; }

    ekit::Entity create() {
        if (picks.size() >= size_t((std::numeric_limits<int>::max)()))
            throw ekit::EkitException("Scene picking IDs exhausted");
        auto e = world->Create();
        try {
            picks.push_back(e);
            ids.emplace(e, int(picks.size() - 1));
        } catch (...) {
            if (!picks.empty() && picks.back() == e) picks.pop_back();
            world->Destroy(e);
            throw;
        }
        return e;
    }
    void destroy(ekit::Entity e) { world->Destroy(e); ids.erase(e); }
    bool valid(ekit::Entity e) const { return world && world->IsAlive(e); }
    int GetPickingID(ekit::Entity e) const {
        auto it = ids.find(e);
        return it == ids.end() ? -1 : it->second;
    }
    ekit::Entity FindPickingEntity(int id) const {
        return id >= 0 && size_t(id) < picks.size() && valid(picks[id]) ? picks[id] : ekit::Entity{};
    }

    template<class T, class... A> T& emplace(ekit::Entity e, A&&... args) {
        ensure<T>();
        return world->Add<Storage<T>>(e, std::forward<A>(args)...).value;
    }
    template<class T, class... A> T& emplace_or_replace(ekit::Entity e, A&&... args) {
        ensure<T>();
        return world->Set<Storage<T>>(e, std::forward<A>(args)...).value;
    }
    template<class T> bool remove(ekit::Entity e) {
        bindType<T>();
        return world->IsComponentRegistered<Storage<T>>() && world->Remove<Storage<T>>(e);
    }
    template<class T, class... F> void patch(ekit::Entity e, F&&... fn) {
        bindType<T>();
        world->Patch<Storage<T>>(e, [&](auto& slot) { (fn(slot.value), ...); });
    }
    template<class T> T& get(ekit::Entity e) { bindType<T>(); return world->Get<Storage<T>>(e).value; }
    template<class T> const T& get(ekit::Entity e) const { bindType<T>(); return std::as_const(*world).Get<Storage<T>>(e).value; }
    template<class T> const T* try_get(ekit::Entity e) const {
        bindType<T>();
        if (!world || !world->IsComponentRegistered<Storage<T>>()) return nullptr;
        auto* slot = std::as_const(*world).TryGet<Storage<T>>(e);
        return slot ? &slot->value : nullptr;
    }
    template<class T> T* try_get(ekit::Entity e) {
        return const_cast<T*>(std::as_const(*this).try_get<T>(e));
    }
    template<class... T> bool all_of(ekit::Entity e) const { return (bool(try_get<T>(e)) && ...); }
    template<class... T> bool any_of(ekit::Entity e) const { return (bool(try_get<T>(e)) || ...); }

    // Iterate the smallest sparse pool in reverse insertion order, as required
    // by existing draw ordering. Defer structural edits until after traversal.
    template<class Registry, class... Ts> class Range {
        Registry& registry;
        const std::vector<ekit::EntityId>* indices = nullptr;
        template<class T> bool consider() {
            registry.template bindType<T>();
            const auto& w = std::as_const(*registry.world);
            if (!w.template IsComponentRegistered<Storage<T>>()) return false;
            const auto& pool = w.template GetSparseStorage<Storage<T>>().Entities();
            if (!indices || pool.size() < indices->size()) indices = &pool;
            return true;
        }
    public:
        explicit Range(Registry& r) : registry(r) {
            if (!registry.world || !(consider<Ts>() && ...)) indices = nullptr;
        }
        bool contains(ekit::Entity e) const { return registry.template all_of<Ts...>(e); }
        size_t size_hint() const { return indices ? indices->size() : 0; }
        size_t size() const requires (sizeof...(Ts) == 1) { return size_hint(); }
        bool empty() const { return begin() == end(); }
        template<class... Us> decltype(auto) get(ekit::Entity e) const {
            if constexpr (sizeof...(Us) == 1) return (registry.template get<Us>(e), ...);
            else return std::forward_as_tuple(registry.template get<Us>(e)...);
        }
        class Iterator {
            const Range* range;
            size_t pos;
            void skip() {
                if constexpr (sizeof...(Ts) > 1)
                    while (pos && !range->contains(**this)) --pos;
            }
        public:
            using value_type = ekit::Entity;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::input_iterator_tag;
            Iterator(const Range* r, size_t n) : range(r), pos(n) { skip(); }
            ekit::Entity operator*() const { return range->registry.world->GetEntity((*range->indices)[pos-1]); }
            Iterator& operator++() { --pos; skip(); return *this; }
            Iterator operator++(int) { auto old = *this; ++*this; return old; }
            bool operator==(const Iterator&) const = default;
        };
        Iterator begin() const { return {this, size_hint()}; }
        Iterator end() const { return {this, 0}; }
    };
    template<class... Ts> auto view() { return Range<SceneWorld, Ts...>(*this); }
    template<class... Ts> auto view() const { return Range<const SceneWorld, Ts...>(*this); }
};
}
