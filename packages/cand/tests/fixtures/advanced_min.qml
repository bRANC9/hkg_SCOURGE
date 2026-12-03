// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Minimal stand-in for the live QHMI_HomeScreenMain_Advanced.qml: the ids, the
// allocator, the pager plumbing and the page-count expressions the tile and card
// injections bind to, nothing else.  The anchor lines are copied verbatim from a
// real (patched) Advanced file so the installer's sed patterns are tested against
// the text they will meet on the car.
// Only used by the host tests (tests/test_qml_install.py, tests/test_card_page.py).
import QtQuick 2.0

Item {
    id: root
    width: 1280
    height: 630
    property int k_nbrOfColumns: 6
    property int k_nbrOfRows: 3
    property int nbrItemsPerPage: k_nbrOfRows*k_nbrOfColumns
    property int k_itemWidth: 306
    property int k_itemHeight: 249
    property int totalPagesNormalMode: 0

    function firstEmptySlot(order) {
        return { page: 0, index: 3 }
    }

    function getModelList(){
        if(totalPagesNormalMode === 3){
            return [pluginPage, listPage1, listPage2, listPage3]
        }else if(totalPagesNormalMode === 2){
            return [pluginPage, listPage1, listPage2]
        }else if(totalPagesNormalMode === 1){
            return [pluginPage, listPage1]
        }else{
            return []
        }
    }

    QListViewHomePage {
        id: homepage
        objectName: "lsvHomePage"
        width: 1280
        height: 630
        orientation: ListView.Horizontal
        model: totalPagesNormalMode == 0 ? 0: totalPagesNormalMode + 1
        snapMode: ListView.SnapOneItem
        displayMarginBeginning: homepage.width*(totalPagesNormalMode + 1)
        delegate: Item {
            width: 1280
            height: 630
        }
    }

    Item {
        id: indicatorGroup
        width: ((totalPagesNormalMode + 1) * 39) + (totalPagesNormalMode * 9)
        Repeater {
            model: (totalPagesNormalMode + 1)
            delegate: Item {
                width: 39
                height: 8
            }
        }
    }

    Item {
        id: menuPage
        x: 0
        y: 90
    }

    Item {
        id: menuPage2
        x: 1280
        y: 90
    }

    function goHistorypage(){
        if(AppHomeModel.currentHomeAdvancedPageIdx <= totalPagesNormalMode)
        {
            homepage.currentIndex = AppHomeModel.currentHomeAdvancedPageIdx
        }
        else
        {
            AppHomeModel.currentHomeAdvancedPageIdx = totalPagesNormalMode
            homepage.currentIndex = AppHomeModel.currentHomeAdvancedPageIdx
        }
    }
}
