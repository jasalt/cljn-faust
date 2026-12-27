{
  description = "cljn-faust development shell";

  inputs = {
    # A checkout of https://github.com/clojurenative/clojurenative next to this
    # one, with submodules initialized. flake.lock pins its commit.
    jank.url = "git+file:../clojurenative?submodules=1";
    # ClojureNative's own nixpkgs: Faust and ClojureNative then share one glibc
    # and libstdc++, so the JIT can load libfaust directly.
    nixpkgs.follows = "jank/nixpkgs";
  };

  outputs = { nixpkgs, jank, ... }:
    let
      forAllSystems = nixpkgs.lib.genAttrs [ "x86_64-linux" "aarch64-linux" ];
    in
    {
      devShells = forAllSystems (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
          jankPkg = jank.packages.${system}.default;
          qt = pkgs.qt6;
          plugins = qt.qtbase.qtPluginPrefix;
          shell = extra: pkgs.mkShellNoCC ({
            # The C++ compiler is for exported programs.
            packages = [ jankPkg pkgs.stdenv.cc ];

            JANK = "${jankPkg}/bin/jank";
            # Not in `packages`: the scripts pass these paths explicitly.
            FAUST_PREFIX = "${pkgs.faust}";
            PORTAUDIO_PREFIX = "${pkgs.portaudio}";
            # Headers for building exported plugins.
            CLAP_PREFIX = "${pkgs.clap}";
            FAUST_LIBRARIES = "${pkgs.faust}/share/faust";
            # Nix's ALSA looks for plugins only in its own package, but the default
            # device of most desktops needs PipeWire's.
            ALSA_PLUGIN_DIR = "${pkgs.pipewire}/lib/alsa-lib";
          } // extra);
        in
        {
          default = shell { };
          # Adds Qt for cljn-faust.ui. Needs a checkout of
          # https://github.com/jasalt/cljn-qt next to this one.
          ui = shell {
            QT_PREFIX = "${qt.qtbase}";
            QT_PLUGIN_PATH = "${qt.qtbase}/${plugins}:${qt.qtwayland}/${plugins}";
            FONTCONFIG_FILE = pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; };
          };
        });
    };
}
