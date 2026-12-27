# BlackBox Reborn source

- Repository: https://github.com/fdavids77/BlackBoxReborn
- Imported revision: `7b86a9d62a974650e0659825758931cd91140827`
- Components included: `Bcore`, `black-reflection`, and `compiler`
- License check: the included `LICENSE` says Apache-2.0, while the upstream README says GPL-3.0. Keep this discrepancy in mind when distributing builds.

The Bcore manifest was trimmed to remove its broad list of guest permissions. Runtime components required by the virtual framework are retained.

`Bcore/src/main/cpp/Dobby/x86` and `x86_64` hold `libdobby.a` as `./gradlew buildModule` makes it from `dobby/`
(`module/build/release/<abi>/dobby/`).
