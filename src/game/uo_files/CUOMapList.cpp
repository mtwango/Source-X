//#include "../../common/sphere_library/sstring.h"
//#include "../../common/CExpression.h"
#include "../../common/CLog.h"
#include "../../common/CServerMap.h"
#include "../../common/CUOInstall.h"
#include "../CServerConfig.h"
#include "CUOMapList.h"
#include <memory>

// MapGeoDataHolder

void CUOMapList::MapGeoDataHolder::clear() noexcept
{
    constexpr MapGeoData invalid_data = MapGeoData::invalid();
    for (auto& map : maps)
    {
        map = invalid_data;
    }
}


// CUOMapList:: Constructors, Destructor, Assign operator.

CUOMapList::CUOMapList() noexcept
{
    Clear();
}

CUOMapList::~CUOMapList() noexcept = default;

// CUOMapList:: Modifiers.

void CUOMapList::Clear() noexcept
{
    m_mapGeoData.clear();
    m_pMapDiffCollection.reset();
}

// Unused
/*
void CUOMapList::ResetMap(uint map, ushort maxx, ushort maxy, ushort iSectorSize, ushort realmapnum, ushort mapid)
{
    MapGeoData& map_data = m_mapGeoData.maps[map];
    map_data.uiSizeX = maxx;
    map_data.uiSizeY = maxy;
    map_data.iSectorSize = iSectorSize;
    map_data.iNum = realmapnum;
    map_data.id = mapid;
}
*/

void CUOMapList::Init()
{
    if (g_Cfg.m_fUseMapDiffs && !m_pMapDiffCollection)
    {
        m_pMapDiffCollection = std::make_unique<CServerMapDiffCollection>();
        m_pMapDiffCollection->Init();
    }

    for ( int i = 0; i < MAP_SUPPORTED_QTY; ++i )
    {
        MapGeoData& map_data = m_mapGeoData.maps[i];
        if ( map_data.fEnabled )	// map marked as available. check whatever it's possible
        {
            //	check coordinates first
            if ( map_data.iNum == -1 )
                map_data.fEnabled = false;
            else if ( map_data.uiSizeX == 0 || map_data.uiSizeY == 0 || map_data.iSectorSize <= 0 )
                map_data.fEnabled = DetectMapSize(i);
        }
    }
}

bool CUOMapList::Load(int map, char *args)
{
    if (( map < 0 ) || ( map >= MAP_SUPPORTED_QTY))
    {
        g_Log.EventError("Invalid map #%d couldn't be initialized.\n", map);
        return false;
    }

    MapGeoData& map_data = m_mapGeoData.maps[map];
    if ( false == map_data.fInitialized )	// disable double intialization
    {
        tchar * ppCmd[5];	// maxx,maxy,sectorsize,mapnum[like 0 for map0/statics0/staidx0],mapid
        const int iCount = Str_ParseCmds(args, ppCmd, ARRAY_COUNT(ppCmd), ",");

        if ( iCount <= 0 )	// simple MAPX= same as disabling the map
        {
            map_data.fEnabled = false;
            map_data.fInitialized = true;
            return true;
        }

        int maxx = 0, maxy = 0, sectorsize = 0, realmapnum = 0, mapid = -1;
        if ( ppCmd[0] ) maxx        = atoi(ppCmd[0]);
        if ( ppCmd[1] ) maxy        = atoi(ppCmd[1]);
        if ( ppCmd[2] ) sectorsize  = atoi(ppCmd[2]);
        if ( ppCmd[3] ) realmapnum  = atoi(ppCmd[3]);
        if ( ppCmd[4] ) mapid       = atoi(ppCmd[4]);

        // zero settings of anything except the real map num means
        if ( maxx )					// skipping the argument
        {
            if (( maxx < 8 ) || (maxx > UINT16_MAX) || ( maxx % 8 ))
            {
                g_Log.EventError("MAP%d: X coord must be a multiple of 8 between 8 and %d (%d is invalid, %d is still effective).\n",
            map, UINT16_MAX, maxx, map_data.uiSizeX);
            }
            else
                map_data.uiSizeX = static_cast<uint16>(maxx);
        }
        if ( maxy )
        {
            if (( maxy < 8 ) || maxy > UINT16_MAX || ( maxy % 8 ))
            {
                g_Log.EventError("MAP%d: Y coord must be a multiple of 8 between 8 and %d (%d is invalid, %d is still effective).\n",
                    map, UINT16_MAX, maxy, map_data.uiSizeY);
            }
            else
                map_data.uiSizeY = static_cast<uint16>(maxy);
        }
        if ( sectorsize > 0 )
        {
            if (sectorsize > INT16_MAX || !IsPowerOfTwo(static_cast<uint>(sectorsize)))
            {
                g_Log.EventError("MAP%d: Invalid SectorSize (%d) is not a power of 2.\n",
                    map, sectorsize);
            }
            else
                map_data.iSectorSize = (int16)sectorsize;
        }
        if ( realmapnum >= 0 )
        {
            if (realmapnum >= MAP_SUPPORTED_QTY)
            {
                g_Log.EventError("MAP%d: Invalid map file number (%d), must be less than %d.\n", map, realmapnum, MAP_SUPPORTED_QTY);
            }
            else
            {
                map_data.iNum = static_cast<int16>(realmapnum);
            }
        }
        if ( mapid >= 0 )
            map_data.iId = (int16)mapid;
    }

    map_data.fInitialized = true;
    return true;
}


// CUOMapList:: Operations.

bool CUOMapList::DetectMapSize(int map) // it sets also the default sector size, if not specified in the ini (<= 0)
{
    if (m_mapGeoData.maps[map].fInitialized == false )
        return false;

    const int index = m_mapGeoData.maps[map].iNum;
    if (index < 0 || index >= MAP_SUPPORTED_QTY)
        return false;

    if (g_Install.m_Maps[index].IsFileOpen() == false)
        return false;

    //
    //	#0 - map0.mul			(felucca, 6144x4096 or 7168x4096, 77070336 or 89915392 bytes)
    //	#1 - map0 or map1.mul	(trammel, 6144x4096 or 7168x4096, 77070336 or 89915392 bytes)
    //	#2 - map2.mul			(ilshenar, 2304x1600, 11289600 bytes)
    //	#3 - map3.mul			(malas, 2560x2048, 16056320 bytes)
    //	#4 - map4.mul			(tokuno islands, 1448x1448, 6421156 bytes)
    //	#5 - map5.mul			(ter mur, 1280x4096, 16056320 bytes)
    //

    constexpr int SECTORSIZE_DEFAULT = 64;  /* 8 x 8 */
    MapGeoData& map_data = m_mapGeoData.maps[map];
    switch (index)
    {
        case 0: // map0.mul
        case 1: // map1.mul
            if (g_Install.m_Maps[index].GetLength() == 89915392 ||			// ML-sized
                !strcmpi(g_Install.m_Maps[index].GetFileExt(), ".uop"))		// UOP are all ML-sized
                //g_Install.m_Maps[index].GetLength() == 89923808)			// (UOP packed)
            {
                // ML+ map
                if (map_data.uiSizeX == 0)
                    map_data.uiSizeX = 7168;
            }
            else
            {
                // Pre ML map
                if (map_data.uiSizeX == 0)
                    map_data.uiSizeX = 6144;
            }

            // Y size is the same for ML and pre-ML.
            if (map_data.uiSizeY == 0)
                map_data.uiSizeY = 4096;

            break;

        case 2: // map2.mul
            if (map_data.uiSizeX == 0)
                map_data.uiSizeX = 2304;
            if (map_data.uiSizeY == 0)
                map_data.uiSizeY = 1600;
            break;

        case 3: // map3.mul
            if (map_data.uiSizeX == 0)
                map_data.uiSizeX = 2560;
            if (map_data.uiSizeY == 0)
                map_data.uiSizeY = 2048;
            break;

        case 4: // map4.mul
            if (map_data.uiSizeX == 0)
                map_data.uiSizeX = 1448;
            if (map_data.uiSizeY == 0)
                map_data.uiSizeY = 1448;
            break;

        case 5: // map5.mul
            if (map_data.uiSizeX == 0)
                map_data.uiSizeX = 1280;
            if (map_data.uiSizeY == 0)
                map_data.uiSizeY = 4096;
            break;

        default:
            DEBUG_ERR(("Unknown map index %d with file size of %d bytes. Please specify the correct size manually.\n",
                index, g_Install.m_Maps[index].GetLength()));
            break;
    }

    if (map_data.iSectorSize <= 0)
    {
        map_data.iSectorSize = SECTORSIZE_DEFAULT;
    }

    return (map_data.uiSizeX > 0 && map_data.uiSizeY > 0 && map_data.iSectorSize > 0);
}

bool CUOMapList::IsMapSupported(int map) const noexcept
{
    return ((map >= 0) && (map < MAP_SUPPORTED_QTY) && m_mapGeoData.maps[map].fEnabled);
}

bool CUOMapList::IsInitialized(int map) const
{
    ASSERT((map >= 0) && (map < MAP_SUPPORTED_QTY));
    return m_mapGeoData.maps[map].fInitialized;
}

int CUOMapList::GetSectorSize(int map) const
{
    ASSERT(IsMapSupported(map));
    ASSERT(m_mapGeoData.maps[map].iSectorSize > 0);
    return m_mapGeoData.maps[map].iSectorSize;
}

int CUOMapList::CalcSectorQty(int map) const
{
    return (CalcSectorCols(map) * CalcSectorRows(map));
}

int CUOMapList::CalcSectorCols(int map) const
{
    ASSERT(IsMapSupported(map));
    const int a = m_mapGeoData.maps[map].uiSizeX;
    const int b = GetSectorSize(map);
    // ceil division: some maps may not have x or y size perfectly dividable by 64 (default sector size),
    //  still we need to make room even for sectors with a smaller number of usable tiles
    return ((a / b) + ((a % b) != 0));
}

int CUOMapList::CalcSectorRows(int map) const
{
    ASSERT(IsMapSupported(map));
    const int a = m_mapGeoData.maps[map].uiSizeY;
    const int b = GetSectorSize(map);
    // ceil division: some maps may not have x or y size perfectly dividable by 64 (default sector size),
    //  still we need to make room even for sectors with a smaller number of usable tiles
    return ((a / b) + ((a % b) != 0));
}

int CUOMapList::GetMapCenterX(int map) const
{
    ASSERT(IsMapSupported(map));
    ASSERT(m_mapGeoData.maps[map].uiSizeX != 0);
    return (m_mapGeoData.maps[map].uiSizeX / 2);
}

int CUOMapList::GetMapCenterY(int map) const
{
    ASSERT(IsMapSupported(map));
    ASSERT(m_mapGeoData.maps[map].uiSizeY != 0);
    return (m_mapGeoData.maps[map].uiSizeY / 2);
}

int CUOMapList::GetMapFileNum(int map) const
{
    ASSERT(IsMapSupported(map));
    ASSERT(m_mapGeoData.maps[map].iNum != -1);
    return m_mapGeoData.maps[map].iNum;
}

int CUOMapList::GetMapID(int map) const
{
    ASSERT(IsMapSupported(map));
    ASSERT(m_mapGeoData.maps[map].iId != -1);
    return m_mapGeoData.maps[map].iId;
}
