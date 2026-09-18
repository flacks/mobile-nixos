{ runCommand, mruby, mobile-nixos }:

runCommand "mobile-lvgui-display-power-tests"
  { nativeBuildInputs = [ mruby ]; }
  ''
    mkdir -p $out
    mrbc -g -o $out/test.mrb ${./lvgui-display-power.rb}
    ${mobile-nixos.stage-1.script-loader}/bin/loader $out/test.mrb > $out/results
    cat $out/results
  ''
