# Predator SMP Head / TNG HIMBO: reported missing lip and throat collisions

Unresolved report. The one confirmed SPS-side difference (the investigation
record is in git history):

- All four bundled SPS profiles explicitly set `margin-multiplier` to zero
  on Gen01-Gen06. The supplied collision-only TNG/HIMBO XML has no active
  bone overrides and uses the FSMP default of one for created skin bones.
- In the local FSMP source, `SkinnedMeshBody::internalUpdate` propagates each
  bone's multiplier and scale into the skinned vertices. The triangle
  collision checker multiplies **both** the shape margin and penetration by
  the average triangle-vertex multiplier. The same shape XML values therefore
  need not produce the same contacts after adding SPS's bone definitions.
- For a triangle weighted only to SPS's zero-multiplier shaft bones, effective
  margin and penetration are zero. The other collider's radius can still
  produce contact; this does not prove that all head collisions are disabled.
- A scalar reproduction of FSMP's contact-plane check uses head-vertex radius
  0.05, signed plane distance -0.2, genital margin 0.1 and penetration 0.5 at
  unit scale. Multiplier one accepts the plane contact; multiplier zero rejects
  it. This is a geometry example, not a full solver test or in-game reproduction.
