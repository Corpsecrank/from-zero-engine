# Water Physics Reference

How the fountain's water should behave, from published measurements, so the
simulation is built on physics rather than guesswork. Gathered 2026-12-19.

## Our fountain's numbers

- Drops leave the spout at 2.1–2.7 m/s upward and fall about 1 m to the pool.
- They hit the water at about 4.5 m/s. Their diameter is about 6 mm.
- Froude number Fr = U² / (g d) ≈ 20 / (9.81 × 0.006) ≈ 345. This is impact speed against gravity.
- Weber number We = ρ U² d / σ ≈ 1000 × 20 × 0.006 / 0.072 ≈ 1700. This is impact speed against surface tension.

## Which kind of splash that makes

Murphy et al. (2015) sort drop-on-pool impacts into five regimes by Fr and We.
At Fr 100–1000 and We 300–2000 the regime is **crown and thick jet**. Our
drops fall inside it. One impact plays out like this:

1. **Crater.** The drop pushes a cavity down into the water.
   - Engel measured temporary craters 7–22 mm deep.
   - The crater's maximum radius grows as Fr^(1/4).
   - The crater's shape, relative to its size, does not depend on Fr.
2. **Crown.** A thin sheet rises around the crater rim, and its top edge breaks
   into small droplets.
3. **Worthington jet.** As the crater collapses, a thick, slow column shoots up
   from its centre and may pinch off a drop. The collapse can trap a bubble.
4. **Ring waves.** Waves spread outward from the impact.

The whole event lasts about 50–100 ms. Crater depth and jet height both grow
with Fr. Water makes the shallowest craters of the liquids tested
(Ammar, Duan and Naterer 2025).

A fountain's landing zone is thousands of these overlapping. Air trapped under
the surface makes the water white and gives the foam its depth.

## How games model it (what we build)

- **Surface waves.** Store the water surface as a grid of heights and step the
  wave equation on the GPU. Each impact pushes a small crater into the grid.
  Waves then spread, cross each other and reflect off the walls and the plinth.
  Sources: Tessendorf's iWave, "Interactive Water Surfaces"; Chentanez and Müller,
  "Real-Time Simulation of Large Bodies of Water with Small Scale Details" (2010).
- **Splash from impacts.** Launch crown droplets and the jet from the real
  landing points and times, at sizes the scaling laws give.
- **Foam and bubbles.** Store foam as an amount over the surface. Impacts add
  to it; it drifts outward and decays. Bubbles under the surface scatter light
  white. Sources: Thürey et al., "Real-time Simulations of Bubbles and Foam within
  a Shallow Water Framework" (SCA 2007); Bagar et al. (2010) form foam where
  the Weber number passes a threshold.

## Sources

- Regimes during liquid drop impact on a liquid pool, JFM:
  https://resolve.cambridge.org/core/journals/journal-of-fluid-mechanics/article/regimes-during-liquid-drop-impact-on-a-liquid-pool/0C7AFF1DBEAA106FE9C7A15E75A007C4
- Regime boundaries as quoted (arXiv 2026): https://arxiv.org/pdf/2604.10491
- Crater Fr^(1/4) scaling: https://arxiv.org/pdf/2305.03709
- Crater depth and jet height against Fr: https://pubs.rsc.org/en/content/articlehtml/2025/sm/d4sm00917g
- Crown and jet scaling: https://par.nsf.gov/servlets/purl/10422039
- Engel's water-drop craters (USGS): https://pubs.usgs.gov/of/1963/0100/report.pdf
- iWave: https://jtessen.people.clemson.edu/reports/papers_files/Interactive_Water_Surfaces.pdf
- Height-field fluids with splash particles: https://matthias-research.github.io/pages/publications/hfFluid.pdf
- Bubbles and foam in shallow water: https://diglib.eg.org:443/xmlui/handle/10.2312/SCA.SCA07.191-198
- Layered particle foam: https://www.cg.tuwien.ac.at/research/publications/2010/bagar2010/bagar2010-draft.pdf
