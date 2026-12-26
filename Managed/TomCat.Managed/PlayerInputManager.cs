namespace TomCat;

public enum PlayerDeviceState { Vacant, Connected, Disconnected }

public interface IGamepadPlayer
{
    uint PlayerSlot { get; }
    int PairedGamepad { get; }
    bool TryJoinGamepad(uint button=7);
    void UnpairGamepad();
}

/// <summary>Lobby for pre-created slots in one scene. Poll before evaluating player actions.</summary>
public sealed class PlayerInputManager
{
    private sealed class Seat(IGamepadPlayer player)
    {
        public readonly IGamepadPlayer Player=player;
        public PlayerDeviceState State;
        public int Device=-1;
    }
    private readonly SortedDictionary<uint,Seat> seats=new();
    public event Action<uint,PlayerDeviceState,int>? Changed;
    public PlayerInputManager(IEnumerable<IGamepadPlayer> players)
    {
        foreach (var player in players)
            if (player.PlayerSlot>=16 || !seats.TryAdd(player.PlayerSlot,new Seat(player)))
                throw new ArgumentException("Invalid or duplicate player slot",nameof(players));
        // Opt out of legacy port-number assignment for the participating slots only.
        foreach (var seat in seats.Values) seat.Player.UnpairGamepad();
    }
    public PlayerDeviceState State(uint slot) => seats[slot].State;
    private void Update(Seat seat,PlayerDeviceState state,int device)
    {
        if (state==seat.State && device==seat.Device) return;
        seat.State=state;
        seat.Device=device;
        Changed?.Invoke(seat.Player.PlayerSlot,state,device);
    }
    public void Leave(uint slot)
    {
        var seat=seats[slot];
        seat.Player.UnpairGamepad();
        Update(seat,PlayerDeviceState.Vacant,-1);
    }
    public void Poll(uint joinButton=7)
    {
        // Keep disconnected seats reserved. Resolve ambiguous reconnects via PairGamepad.
        foreach (var seat in seats.Values)
        {
            int device=seat.Player.PairedGamepad;
            if (device<0 && seat.State==PlayerDeviceState.Vacant && seat.Player.TryJoinGamepad(joinButton))
                device=seat.Player.PairedGamepad;
            if (device>=0) Update(seat,PlayerDeviceState.Connected,device);
            else if (seat.State==PlayerDeviceState.Connected) Update(seat,PlayerDeviceState.Disconnected,-1);
        }
    }
}
