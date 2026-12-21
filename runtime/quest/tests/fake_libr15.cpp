// A stand-in named libr15.so for identity_test: any small library will do, it only has to be NOT the game's build.
extern "C" int evr_fake_r15_marker(int x) { return x + 15; }
