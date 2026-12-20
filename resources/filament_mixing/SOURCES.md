# Offline colour data

* `standard_color_recipes.json` ships unchanged from [OrcaSlicer 40c05129](https://github.com/OrcaSlicer/OrcaSlicer/blob/40c05129f566f3aef354ef4f9a6b3761fc678365/resources/filament_mixing/standard_color_recipes.json), [AGPL v3](https://github.com/OrcaSlicer/OrcaSlicer/blob/40c05129f566f3aef354ef4f9a6b3761fc678365/LICENSE.txt).
  The source tags are 486 measured and 30 interpolated PLA Basic recipes.
  Each mode has independent measurements, even for Yellow + White.
* `base_color_spectra.json` ships unchanged from [CrealityOfficial/CrealityPrint v7.3.3](https://github.com/CrealityOfficial/CrealityPrint/blob/v7.3.3/resources/filament_mixing/base_color_spectra.json),
  [AGPL v3](https://github.com/CrealityOfficial/CrealityPrint/blob/v7.3.3/README.md#license).
  The file gives Hyper PLA reference reflectance in percent at 360 through
  780 nm in 10 nm steps. Only 400 through 700 nm contain nonzero samples.
  The calculation preserves the supplied zeros. No observation outside that
  interval is inferred. Eight roles share five distinct product IDs.
  RYBW Blue and CMYW Cyan both use 3301010341. The official RGB values
  describe the pure endpoints. Mixed spectra use a local single-constant
  Kubelka-Munk approximation for opaque material with equal scattering.
  Layer order, backing, geometry and spool variation require print validation.
* `cie_d65_1931_2deg.csv` is a separate dataset adapted from two tables by
  the International Commission on Illumination (CIE), Vienna, AT (2019).
  The tables and this adaptation are licensed under
  [Creative Commons Attribution-ShareAlike 4.0 International](https://creativecommons.org/licenses/by-sa/4.0/).
  We selected 360 through 780 nm in 10 nm steps, joined on wavelength and
  retained the published numbers. Columns are nm, D65, x-bar, y-bar, z-bar.
  - [CIE standard illuminant D65](https://doi.org/10.25039/CIE.DS.hjfjmt59)
    ([metadata](https://files.cie.co.at/Publications-datasets/CIE_std_illum_D65.csv_metadata_v2.json)).
    Original SHA-256 `e76f210bffff3d552ef7113025da5f325d5dfec200dd4b878b1a2f3a507032cb`.
  - [Colour-matching functions of CIE 1931 standard colorimetric observer](https://doi.org/10.25039/CIE.DS.xvudnb9b)
    ([metadata](https://files.cie.co.at/Publications-datasets/CIE_xyz_1931_2deg.csv_metadata.json)).
    Original SHA-256 `fa663e3535a7e0763a745993a1f0a192eb0275ac46ad2d1befd7626841e713c1`.

The application includes the AGPL v3 license in `LICENSE`. No warranty is
provided. Colour differences compare target and prediction under D65/2 degrees.
They do not measure the error of a physical print.
