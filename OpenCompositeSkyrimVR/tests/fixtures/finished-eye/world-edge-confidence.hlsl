// Resolve carries source-border confidence separately from current/history
// provenance. It already applies the same depth-consistency rule as color.
Texture2D<float> edgeConfidence : register(t12);
float EdgeConfidence(uint2 p) { return edgeConfidence[p]; }
