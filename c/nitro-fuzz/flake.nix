{
  description = "Flake for developing brotli investigation";

  inputs = {
    nixpkgs.url = "github:nixos/nixpkgs/nixpkgs-unstable";
  };

  outputs =
    { nixpkgs, ... }:
    let
      lib = nixpkgs.lib;

      forSystem =
        system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          llvm = pkgs.llvmPackages;
        in
        pkgs.mkShell.override { stdenv = pkgs.clangStdenv; } {
          hardeningDisable = [ "all" ];

          packages = [
            llvm.llvm
            llvm.compiler-rt
            pkgs.cmake
          ];
        };

      systems = [
        "aarch64-darwin"
        "aarch64-linux"
        "x86_64-linux"
      ];
    in
    {
      devShells = lib.genAttrs systems (system: {
        default = forSystem system;
      });
    };
}
