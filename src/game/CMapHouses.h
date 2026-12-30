/**
* @file CMapHouses.h
* @brief Finds the houses which are part of the map (made of statics) inside an area.
*/

#ifndef _INC_CMAPHOUSES_H
#define _INC_CMAPHOUSES_H

#include "../common/CRect.h"
#include <vector>

class CRegionBase;

/*
* @brief Which tiles of an area are enclosed by the walls of a building.
*
* Made once per area from the statics, then it's only a lookup. The openings for the doors are recognized by their
* shape (one or two free tiles between two walls), so it doesn't matter if a door is there, or if it's open.
* The tiles with the outer walls, and what is outside of them, aren't inside. The doorways are.
*/
class CMapHouses
{
    CRect _rect;                    // The area, with a border around it.
    std::vector<ushort> _vHouse;    // For each tile, 0 = not inside a house, or the number of the house.

public:
    explicit CMapHouses(const CRegionBase& area);

    // 0 = not inside a house, otherwise a number which is different for each building of the area.
    ushort GetHouseAt(int x, int y) const noexcept;

    CMapHouses(const CMapHouses& copy) = delete;
    CMapHouses& operator=(const CMapHouses& other) = delete;

private:
    // Returns the number of tiles of the area found to be inside.
    uint Find(const CRegionBase& area, const std::vector<bool>& vWall, bool fLongPassages);
};

#endif // _INC_CMAPHOUSES_H
