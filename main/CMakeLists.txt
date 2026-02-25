# Embed the server root certificate into the final binary
#
# (If this was a component, we would set COMPONENT_EMBED_TXTFILES here.)
idf_component_register(SRCS main.c
                    INCLUDE_DIRS ./includes
                    PRIV_REQUIRES 
                        do_iperf
                        ethernet_connect)
