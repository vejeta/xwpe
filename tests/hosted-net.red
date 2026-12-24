# hosted-net.red -- the offenders tests/check-hosted-net.sh finds on the head.
#
# One `key<TAB>finding` per line.  The check is green while exactly these are
# found: a new offender is red, and so is a line whose offender is gone (the
# owner landed, remove it).  The pass that lands the owner empties this file.
C1|wpe_contain_cli_text	HOSTCMD-NO-NETWORK: a profile names its own network
C1|wpe_contain_cli_text_web	HOSTCMD-NO-NETWORK: a profile names its own network
C1|wpe_contain_host_claude	HOSTCMD-NO-NETWORK: a profile names its own network
C1|wpe_contain_host_claude_web	HOSTCMD-NO-NETWORK: a profile names its own network
C1|wpe_contain_host_command	HOSTCMD-NO-NETWORK: a profile names its own network
C1|wpe_contain_host_command_own	the user's own command has the network of his terminal: the third answer the owner is to give, named by the profile until it lands
C1|wpe_contain_local_model	HOSTCMD-NO-NETWORK: a profile names its own network
C2b|contain_endpoint_of	HOSTCMD-NO-NETWORK: a second reader of the profile's net
C2b|wpe_contain_egress_note	HOSTCMD-NO-NETWORK: a second reader of the profile's net
C3|we_ai.c:ai_claudecli_spawn	HOSTCMD-NO-NETWORK: the caller picks the network by the web switch
C3|we_ai.c:wpe_contain_cli_text_web	HOSTCMD-NO-NETWORK: the caller picks the network by the web switch
C3|we_ai_host.c:host_profile	HOSTCMD-NO-NETWORK: the caller picks the network by the web switch
C3|we_ai_host.c:wpe_contain_host_claude_web	HOSTCMD-NO-NETWORK: the caller picks the network by the web switch
C10|HTTPS_PROXY	hosted-open-net C9: three lists spell the proxy variables
