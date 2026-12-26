#pragma once
#include "TomCat/Core/Input.h"
#include <optional>

namespace TomCat {
// The platform identifies a model, not a specific unit. Never guess between identical pads.
std::string GamepadModel(uint32_t index);

class GamepadPairing
{
public:
    static constexpr uint32_t None = Input::MaximumGamepads;
    using Devices = std::array<std::string, None>;
    struct Pair { uint32_t Device = None; std::string Model; bool Automatic = true; };
    uint32_t Device(uint32_t slot) const { return slot < None ? m_Pairs[slot].Device : None; }
    bool Assign(uint32_t slot, uint32_t device, const Devices& devices)
    {
        if (slot >= None || device >= None || devices[device].empty()) return false;
        for (uint32_t i=0; i<None; ++i)
            if (i != slot && Device(i) == device) return false;
        m_Pairs[slot] = {device,devices[device],false};
        return true;
    }
    void Release(uint32_t slot)
    {
        if (slot < None) m_Pairs[slot] = {None,{},false};
    }
    void Close(uint32_t slot) { if (slot < None) m_Pairs[slot] = {}; }
    void Refresh(const Devices& devices, const std::array<bool,None>& active)
    {
        for (auto& p : m_Pairs)
            if (p.Device < None && devices[p.Device] != p.Model) p.Device = None;
        // A disconnected player's reservation has precedence over automatic slot matching.
        for (uint32_t i=0; i<None; ++i)
        {
            auto& p=m_Pairs[i];
            if (!active[i] || p.Device!=None || p.Model.empty()) continue;
            uint32_t pending=0, available=0, candidate=None;
            for (uint32_t j=0;j<None;++j)
            {
                if (m_Pairs[j].Model==p.Model && Device(j)==None) ++pending;
                if (devices[j]==p.Model && !Claimed(j)) { ++available; candidate=j; }
            }
            if (pending==1 && available==1) p.Device=candidate;
        }
        for (uint32_t i=0;i<None;++i)
        {
            auto& p=m_Pairs[i];
            if (!active[i] || !p.Automatic || !p.Model.empty() || devices[i].empty() || Claimed(i)) continue;
            bool reserved=false;
            for (const auto& other:m_Pairs)
                if (other.Device==None && other.Model==devices[i]) reserved=true;
            if (!reserved) p={i,devices[i],true};
        }
    }
private:
    bool Claimed(uint32_t device) const
    {
        for (const auto& p:m_Pairs) if (p.Device==device) return true;
        return false;
    }
    std::array<Pair,None> m_Pairs{};
};
}
