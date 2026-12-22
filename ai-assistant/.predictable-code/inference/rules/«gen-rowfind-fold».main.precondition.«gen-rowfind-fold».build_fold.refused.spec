rule "«gen-rowfind-fold»_main_inherits_«gen-rowfind-fold»_build_fold_refused"
  tier: pure
  effect: pure
  given:
  when: call build_fold_would_throw "Refused"
  then:
    throw "Refused"
  examples:
    example "caller hits «gen-rowfind-fold».build_fold guard":
      inputs:
      expected: error "Refused"