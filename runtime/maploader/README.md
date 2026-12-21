# EvrMapLoader.dll

The map loader `src/maps/maps_pc.cpp` starts (host ABI 2, `src/maps/evr_map_loader_abi.h`), prebuilt. Its source is in
EchoConstruct (`loader/plugin`, target `EvrMapLoader`, MSVC); its licence is MIT. `release.yml` copies it beside
`evr-runtime.dll`.
