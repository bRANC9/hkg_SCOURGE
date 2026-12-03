               // CAND_PAYLOAD_260128 CAND_TILE_260128
               // One instance per grid page, placed by the shared allocator
               // (root.firstEmptySlot) exactly like the battery/wifi/tweaks/
               // fake-engine tiles.
               CanTile {
                   id: canTile@PAGE@
                   property var slot: root.firstEmptySlot(@ORD@)
                   visible: slot !== null && slot !== undefined && slot.page === @PAGE0@
                   property int cellX: @MENU@.x + (slot !== null && slot !== undefined && slot.page === @PAGE0@ ? (slot.index % k_nbrOfColumns) * k_itemWidth : 0)
                   property int cellY: @MENU@.y + (slot !== null && slot !== undefined && slot.page === @PAGE0@ ? Math.floor(slot.index / k_nbrOfColumns) * k_itemHeight : 0)
                   x: Math.max(0, Math.min(cellX, root.width - k_itemWidth))
                   y: Math.max(0, Math.min(cellY, root.height - k_itemHeight))
                   width: k_itemWidth
                   height: k_itemHeight
                   z: 7
                   onClicked: canPage.open()
               }
