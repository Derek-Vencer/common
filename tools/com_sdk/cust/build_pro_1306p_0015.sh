#!/bin/bash

TARGET_LIST="best1306p"
CHIPID="best1306p"
COMMAND=$1

OTA_CFG="BES_OTA=1 OTA_BIN_COMPRESSED=1"
ENC_CFG="SPEECH_TX_1MIC_NS=1 SPEECH_TX_AEC2FLOAT=1 SPEECH_TX_COMPEXP=1 SPEECH_TX_POST_GAIN=1 SPEECH_RX_EQ=1 SPEECH_RX_POST_GAIN=1"
GFPS_CFG="BLE=1 GFPS_ENABLE=1 BLE_BATT=1"
ANC_CFG="ANC_ENABLE=1"
LIB_CFG="BES_LIB_DIR=lib/bes/best1306p/PRO_0015"
set -e

# Existing customer script defaults to BQB_PTS_TEST=1.
# Independent test patches; BQB_PTS_TEST=0 uses the original vendor libraries.
BQB_PTS_TEST=${BQB_PTS_TEST:-1}
BQB_L2CAP_8000=${BQB_L2CAP_8000:-1}
BQB_AAC_INVALID_DRC=${BQB_AAC_INVALID_DRC:-1}
for flag in "$BQB_PTS_TEST" "$BQB_L2CAP_8000" "$BQB_AAC_INVALID_DRC"; do
    case "$flag" in
        0|1) ;;
        *) echo "BQB flags must be 0 or 1" >&2; exit 1 ;;
    esac
done

if [[ "$COMMAND" == gen_lib && "$BQB_PTS_TEST" == 1 &&
      ( "$BQB_L2CAP_8000" == 1 || "$BQB_AAC_INVALID_DRC" == 1 ) ]]; then
    echo "gen_lib does not use patched archives; set both BQB patch flags to 0" >&2
    exit 1
fi

if [[ "$BQB_PTS_TEST" == 1 && "$COMMAND" != clean && "$COMMAND" != gen_lib ]]; then
    if [[ "$BQB_AAC_INVALID_DRC" == 1 ]]; then
        python3 tools/com_sdk/cust/prepare_bqb_aac_invalid_drc.py --l2cap "$BQB_L2CAP_8000"
        LIB_CFG="BES_LIB_DIR=out/bqb_aac_invalid_drc/PRO_0015"
    elif [[ "$BQB_L2CAP_8000" == 1 ]]; then
        python3 tools/com_sdk/cust/prepare_bqb_l2cap_8000.py
        LIB_CFG="BES_LIB_DIR=out/bqb_l2cap_8000/PRO_0015"
    fi
fi
echo "[NTT_BQB] PTS=$BQB_PTS_TEST L2CAP_8000=$BQB_L2CAP_8000 AAC_INVALID_DRC=$BQB_AAC_INVALID_DRC"

BUILD_CUSTOMER_CFG="$OTA_CFG $ENC_CFG $GFPS_CFG $ANC_CFG $LIB_CFG \
                    POWER_ON_ENTER_TWS_PAIRING_ENABLED=1 CUSTOM_BITRATE=1 BQB_PTS_TEST=$BQB_PTS_TEST \
                    CHG_OUT_PWRON=1 AUDIO_DRC=1 AUDIO_LIMITER=0 \
                    AUDIO_DEBUG=0 AUDIO_DEBUG_CMD=0 TRACE_BUF_SIZE=40*1024"

if [[ "$COMMAND" == "clean" ]];
then
    make T=$TARGET_LIST clean ||{ echo "$LINENO command failed"; exit 1; }
elif [[ "$COMMAND" == "gen_lib" ]];
then
    make T=$TARGET_LIST $BUILD_CUSTOMER_CFG -j64 GEN_LIB=1 ||{ echo "$LINENO command failed"; exit 1; }
    make T=prod_test/ota_copy CHIP=$CHIPID OTA_BIN_COMPRESSED=1 DEBUG=1 -j64 GEN_LIB=1 $LIB_CFG ||{ echo "$LINENO command failed"; exit 1; }
elif [[ "$COMMAND" == 'lst' ]];
then
    make T=$TARGET_LIST $BUILD_CUSTOMER_CFG -j64 lst all ||{ echo "$LINENO command failed"; exit 1; }
else
    make T=$TARGET_LIST $BUILD_CUSTOMER_CFG -j64 ||{ echo "$LINENO command failed"; exit 1; }
    make T=prod_test/ota_copy CHIP=$CHIPID OTA_BIN_COMPRESSED=1 DEBUG=1 $LIB_CFG -j64 ||{ echo "$LINENO command failed"; exit 1; }
fi
echo $BUILD_CUSTOMER_CFG
