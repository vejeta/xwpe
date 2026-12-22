rule "«gen-rowfind-fold»_build_fold_inherits_«gen-rowfind-fold»_check_one_image_refused"
  tier: pure
  effect: pure
  given:
  when: call check_one_image_would_throw "Refused"
  then:
    throw "Refused"
  examples:
    example "caller hits «gen-rowfind-fold».check_one_image guard":
      inputs:
      expected: error "Refused"