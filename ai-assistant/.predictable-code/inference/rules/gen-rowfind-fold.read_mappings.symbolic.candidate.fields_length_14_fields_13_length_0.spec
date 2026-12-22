rule "gen-rowfind-fold_read_mappings_requires_fields_length_14_fields_13_length_0"
  tier: pure
  effect: pure
  given:
  when: call precondition "fields.length < 14 || fields[13].length <= 0"
  then:
    throw "fields.length < 14 || fields[13].length <= 0"
  contracts:
    pre: call requires "fields.length < 14 || fields[13].length <= 0"
  examples: