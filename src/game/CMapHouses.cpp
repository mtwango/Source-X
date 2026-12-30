#include "../common/CLog.h"
#include "../common/CServerMap.h"
#include "uo_files/uofiles_macros.h"
#include "uo_files/CUOItemInfo.h"
#include "uo_files/CUOStaticItemRec.h"
#include "CMapHouses.h"
#include "CRegionBase.h"
#include "CWorldMap.h"

// Tiles checked around the area: its rects can leave out some walls.
static constexpr int kiBorder = 8;
// An area bigger than this is certainly not meant to be used for its houses.
static constexpr int64 kiMaxTiles = 1024 * 1024;
// Widest opening for a door.
static constexpr int kiMaxDoorWidth = 2;
// Less tiles than these are not a house.
static constexpr uint kuiMinHouseTiles = 12;
// A wall has to block the height between these, starting from the ground (so not a fence nor an upper floor).
static constexpr int kiWallZ = 10;

CMapHouses::CMapHouses(const CRegionBase& area)
{
    ADDTOCALLSTACK("CMapHouses::CMapHouses");
    if (area.IsRegionEmpty())
    {
        _rect.SetRectEmpty();
        return;
    }

    _rect = area.m_rectUnion;
    _rect.UnionPoint(_rect.m_left - kiBorder, _rect.m_top - kiBorder);
    _rect.UnionPoint(_rect.m_right - 1 + kiBorder, _rect.m_bottom - 1 + kiBorder);

    const int iWidth = _rect.GetWidth(), iHeight = _rect.GetHeight();
    if ((int64)iWidth * iHeight > kiMaxTiles)
    {
        g_Log.EventWarn("Area at %d,%d,%d is too big (%dx%d) to look for the houses in the map.\n",
            _rect.m_left, _rect.m_top, _rect.m_map, iWidth, iHeight);
        return;
    }

    std::vector<bool> vWall((size_t)iWidth * iHeight, false);
    for (int by = maximum(_rect.m_top, 0) & ~7; by < _rect.m_bottom; by += 8)
    {
        for (int bx = maximum(_rect.m_left, 0) & ~7; bx < _rect.m_right; bx += 8)
        {
            const CPointMap ptBlock((short)bx, (short)by, 0, (uchar)_rect.m_map);
            const CServerMapBlock* pBlock = ptBlock.IsValidXY() ? CWorldMap::GetMapBlock(ptBlock) : nullptr;
            if (!pBlock)
                continue;

            const uint uiStatics = pBlock->m_Statics.GetStaticQty();
            for (uint i = 0; i < uiStatics; ++i)
            {
                const CUOStaticItemRec* pStatic = pBlock->m_Statics.GetStatic(i);
                const int x = bx + pStatic->m_x, y = by + pStatic->m_y;
                if (!_rect.IsInsideX(x) || !_rect.IsInsideY(y))
                    continue;

                const CUOItemInfo info(pStatic->GetDispID());
                if (!(info.m_flags & UFLAG1_WALL) || (info.m_flags & UFLAG4_ROOF))
                    continue;

                const int iGroundZ = (char)pBlock->GetTerrain(pStatic->m_x, pStatic->m_y)->m_z;
                const int iZ = (char)pStatic->m_z;
                if ((iZ <= iGroundZ + kiWallZ) && (iZ + info.m_height >= iGroundZ + kiWallZ))
                    vWall[(size_t)(y - _rect.m_top) * iWidth + (x - _rect.m_left)] = true;
            }
        }
    }

    // Usually there's something behind a door. If this way there are no houses, look also for the ones with
    // the door at the end of a passage.
    if (Find(area, vWall, false) < kuiMinHouseTiles)
        Find(area, vWall, true);
}

ushort CMapHouses::GetHouseAt(int x, int y) const noexcept
{
    if (_vHouse.empty() || !_rect.IsInsideX(x) || !_rect.IsInsideY(y))
        return 0;
    return _vHouse[(size_t)(y - _rect.m_top) * _rect.GetWidth() + (x - _rect.m_left)];
}

uint CMapHouses::Find(const CRegionBase& area, const std::vector<bool>& vWall, bool fLongPassages)
{
    ADDTOCALLSTACK("CMapHouses::Find");
    enum : uchar
    {
        OPENING_X   = 0x01,     // Free, between two walls at west and east. Passed walking north - south.
        OPENING_Y   = 0x02,     // Free, between two walls at north and south. Passed walking west - east.
        DOORWAY     = 0x04,     // An opening which could have a door.
        OUTSIDE     = 0x08
    };

    const int iWidth = _rect.GetWidth(), iHeight = _rect.GetHeight(), iTiles = iWidth * iHeight;
    std::vector<uchar> vFlags(iTiles, 0);
    std::vector<int> vToVisit;

    // Is there a flag on a near tile? (never past the border)
    const auto HasFlag = [&](int x, int y, uchar uiFlag) -> bool
    {
        return (x >= 0) && (x < iWidth) && (y >= 0) && (y < iHeight) && (vFlags[y * iWidth + x] & uiFlag);
    };
    const auto IsWall = [&](int x, int y) -> bool
    {
        return (x >= 0) && (x < iWidth) && (y >= 0) && (y < iHeight) && vWall[y * iWidth + x];
    };

    for (int i = 0; i < iTiles; ++i)
    {
        if (!vWall[i])
            continue;
        const int x = i % iWidth, y = i / iWidth;
        for (int iDir = 0; iDir < 2; ++iDir)
        {
            const int dx = iDir ? 0 : 1, dy = iDir ? 1 : 0;
            int iFree = 0;
            while ((iFree <= kiMaxDoorWidth) && !IsWall(x + dx * (iFree + 1), y + dy * (iFree + 1)))
                ++iFree;
            if (iFree > kiMaxDoorWidth)
                continue;
            for (int k = 1; k <= iFree; ++k)
                vFlags[(y + dy * k) * iWidth + (x + dx * k)] |= (iDir ? OPENING_Y : OPENING_X);
        }
    }

    // A doorway is one tile deep, otherwise it's the space between two buildings.
    for (int i = 0; i < iTiles; ++i)
    {
        const int x = i % iWidth, y = i / iWidth;
        const int iNearX = HasFlag(x, y - 1, OPENING_X) + HasFlag(x, y + 1, OPENING_X);
        const int iNearY = HasFlag(x - 1, y, OPENING_Y) + HasFlag(x + 1, y, OPENING_Y);
        const int iNearMax = fLongPassages ? 1 : 0;
        if (((vFlags[i] & OPENING_X) && (iNearX <= iNearMax)) || ((vFlags[i] & OPENING_Y) && (iNearY <= iNearMax)))
            vFlags[i] |= DOORWAY;
    }

    // Everything that can be reached from the border, without passing by walls and doorways, is outside.
    for (int x = 0; x < iWidth; ++x)
    {
        vToVisit.push_back(x);
        vToVisit.push_back((iHeight - 1) * iWidth + x);
    }
    for (int y = 0; y < iHeight; ++y)
    {
        vToVisit.push_back(y * iWidth);
        vToVisit.push_back(y * iWidth + iWidth - 1);
    }
    while (!vToVisit.empty())
    {
        const int i = vToVisit.back();
        vToVisit.pop_back();
        if (vWall[i] || (vFlags[i] & (OUTSIDE|DOORWAY)))
            continue;
        vFlags[i] |= OUTSIDE;

        const int x = i % iWidth, y = i / iWidth;
        if (x > 0)
            vToVisit.push_back(i - 1);
        if (x < iWidth - 1)
            vToVisit.push_back(i + 1);
        if (y > 0)
            vToVisit.push_back(i - iWidth);
        if (y < iHeight - 1)
            vToVisit.push_back(i + iWidth);
    }

    if (fLongPassages)
    {
        // The passages were closed at both ends: open them again up to the last tile before a building.
        bool fChanged = true;
        while (fChanged)
        {
            fChanged = false;
            for (int i = 0; i < iTiles; ++i)
            {
                if (vWall[i] || (vFlags[i] & OUTSIDE) || !(vFlags[i] & (OPENING_X|OPENING_Y)))
                    continue;
                const int x = i % iWidth, y = i / iWidth;
                for (int iDir = 0; iDir < 2; ++iDir)
                {
                    const uchar uiOpening = iDir ? OPENING_Y : OPENING_X;
                    if (!(vFlags[i] & uiOpening))
                        continue;
                    const int dx = iDir ? 1 : 0, dy = iDir ? 0 : 1;
                    const bool fOut1 = HasFlag(x - dx, y - dy, OUTSIDE), fOut2 = HasFlag(x + dx, y + dy, OUTSIDE);
                    const bool fGoesOn1 = fOut1 || IsWall(x - dx, y - dy) || HasFlag(x - dx, y - dy, uiOpening);
                    const bool fGoesOn2 = fOut2 || IsWall(x + dx, y + dy) || HasFlag(x + dx, y + dy, uiOpening);
                    if ((fOut1 || fOut2) && fGoesOn1 && fGoesOn2)
                    {
                        vFlags[i] |= OUTSIDE;
                        fChanged = true;
                        break;
                    }
                }
            }
        }
    }

    // Number the buildings, with their walls. The outer walls and the openings which lead to nothing aren't inside.
    _vHouse.assign(iTiles, 0);
    std::vector<bool> vDone(iTiles, false);
    uint uiFound = 0;
    ushort uiHouse = 0;
    for (int iStart = 0; iStart < iTiles; ++iStart)
    {
        if (vDone[iStart] || (vFlags[iStart] & OUTSIDE))
            continue;
        if (++uiHouse == UINT16_MAX)
            break;

        vDone[iStart] = true;
        vToVisit.push_back(iStart);
        while (!vToVisit.empty())
        {
            const int i = vToVisit.back();
            vToVisit.pop_back();
            const int x = i % iWidth, y = i / iWidth;
            bool fNearOutside = false, fNearInside = false;
            for (int ny = y - 1; ny <= y + 1; ++ny)
            {
                for (int nx = x - 1; nx <= x + 1; ++nx)
                {
                    if ((nx < 0) || (nx >= iWidth) || (ny < 0) || (ny >= iHeight))
                    {
                        fNearOutside = true;
                        continue;
                    }
                    const int iNear = ny * iWidth + nx;
                    if (vFlags[iNear] & OUTSIDE)
                    {
                        fNearOutside = true;
                        continue;
                    }
                    if (((nx == x) != (ny == y)) && !vWall[iNear] && !(vFlags[iNear] & DOORWAY))
                        fNearInside = true;
                    if (!vDone[iNear])
                    {
                        vDone[iNear] = true;
                        vToVisit.push_back(iNear);
                    }
                }
            }

            if (vWall[i] ? fNearOutside : ((vFlags[i] & DOORWAY) && !fNearInside))
                continue;
            _vHouse[i] = uiHouse;
            if (!vWall[i] && area.IsInside2d(CPointMap((short)(x + _rect.m_left), (short)(y + _rect.m_top), 0, (uchar)_rect.m_map)))
                ++uiFound;
        }
    }
    return uiFound;
}
