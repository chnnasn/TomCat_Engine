using System;
using TomCat;

public sealed class EmissionDemo : MonoBehaviour
{
    ParticleSystem emitter;
    UIText readout;
    int last = -1;
    float elapsed;

    private void Start()
    {
        emitter = GetComponent<ParticleSystem>();
        var canvas = World.CreateEntity("Emission readout");
        canvas.AddComponent<Canvas>();
        var label = World.CreateEntity("Rate", default, canvas);
        var rect = label.AddComponent<RectTransform>();
        rect.AnchorMin = rect.AnchorMax = rect.Pivot = new Vector2(0f, 1f);
        rect.AnchoredPosition = new Vector2(25f, -22f);
        rect.SizeDelta = new Vector2(550f, 58f);
        readout = label.AddComponent<UIText>();
        readout.FontSize = 30f;
    }

    private void Update()
    {
        elapsed += Time.deltaTime;
        float phase = elapsed % 10f;
        float u = Math.Clamp((phase < 6f ? phase - 1.5f : 9f - phase) / 3f, 0f, 1f);
        int rate = 5 + 5 * (int)MathF.Round(35f * u);
        if (rate == last) return;
        emitter.EmissionRate = rate;
        last = rate;
        readout.Text = $"Emission   {rate} particles/s";
    }
}
