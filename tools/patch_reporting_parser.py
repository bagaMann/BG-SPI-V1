"""Fix Configure Reporting record counting and validate incoming record bounds."""

from pathlib import Path
import sys

OLD = """    while (pBuf < (pCmd->pData + pCmd->dataLen)) {
        numAttr++;

        direction = *pBuf++;
        pBuf += 2;

        if (direction == ZCL_SEND_ATTR_REPORTS) {
            dataType = *pBuf++;
            pBuf += 4;

            if (zcl_analogDataType(dataType)) {
                reportChangeLen = zcl_getDataTypeLen(dataType);
                pBuf += reportChangeLen;

                dataLen += reportChangeLen;
            } else {
                pBuf++;
            }
        } else {
            pBuf += 2;
        }
    }

    u8 len = sizeof(zclCfgReportCmd_t) + numAttr * sizeof(zclCfgReportRec_t);"""

NEW = """    const u8 *end = pCmd->pData + pCmd->dataLen;
    while (pBuf < end) {
        if (end - pBuf < 3 || numAttr == 0xff)
            return NULL;
        numAttr++;
        direction = *pBuf++;
        pBuf += 2;
        if (direction == ZCL_SEND_ATTR_REPORTS) {
            if (end - pBuf < 5)
                return NULL;
            dataType = *pBuf++;
            pBuf += 4;
            /* Discrete types, including enum/bitmap, have no reportableChange. */
            if (zcl_analogDataType(dataType)) {
                reportChangeLen = zcl_getDataTypeLen(dataType);
                if (end - pBuf < reportChangeLen)
                    return NULL;
                pBuf += reportChangeLen;
                dataLen += reportChangeLen;
            }
        } else if (direction == ZCL_EXPECT_ATTR_REPORTS) {
            if (end - pBuf < 2)
                return NULL;
            pBuf += 2;
        } else {
            return NULL;
        }
    }

    u16 len = sizeof(zclCfgReportCmd_t) + numAttr * sizeof(zclCfgReportRec_t);"""


def patch(source):
    if source.count(OLD) != 1:
        raise ValueError("Unexpected Configure Reporting parser")
    return source.replace(OLD, NEW)


if __name__ == "__main__":
    path = Path(sys.argv[1])
    path.write_text(patch(path.read_text()))
