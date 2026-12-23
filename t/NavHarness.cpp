/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "NavHarness.h"

#include "CornerPath.h"
#include "DetourAlloc.h"
#include "DetourCommon.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "DetourStatus.h"
#include "MMapMgr.h"
#include "MapDefines.h"
#include "MapHeights.h"
#include "PathGenerator.h"
#include "Ai/Dungeon/DungeonClear/Data/DcNavPenaltyRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

namespace DcNavHarness
{
    namespace
    {
        namespace fs = std::filesystem;

        // Read one .mmtile and add it to the navmesh. Mirrors MMapMgr::LoadTile
        // but takes an explicit path (the harness loads from a sliced data dir,
        // not the config DataDir) and derives the tile coords from the tile data
        // header rather than the filename.
        bool AddTileFromFile(dtNavMesh* navMesh, fs::path const& path)
        {
            FILE* file = std::fopen(path.string().c_str(), "rb");
            if (!file)
                return false;

            MmapTileHeader fileHeader;
            if (std::fread(&fileHeader, sizeof(MmapTileHeader), 1, file) != 1 ||
                fileHeader.mmapMagic != MMAP_MAGIC ||
                fileHeader.mmapVersion != MMAP_VERSION)
            {
                std::fclose(file);
                return false;
            }

            unsigned char* data =
                static_cast<unsigned char*>(dtAlloc(fileHeader.size, DT_ALLOC_PERM));
            if (!data)
            {
                std::fclose(file);
                return false;
            }
            if (std::fread(data, fileHeader.size, 1, file) != 1)
            {
                dtFree(data);
                std::fclose(file);
                return false;
            }
            std::fclose(file);

            dtTileRef ref = 0;
            // DT_TILE_FREE_DATA: detour now owns `data` and frees it on removeTile.
            if (dtStatusSucceed(navMesh->addTile(data, fileHeader.size,
                                                 DT_TILE_FREE_DATA, 0, &ref)))
                return true;

            dtFree(data);
            return false;
        }
    }

    std::shared_ptr<dtNavMesh> LoadMap(std::string const& mapDataDir, uint32_t mapId)
    {
        fs::path const mmapsDir = fs::path(mapDataDir) / "mmaps";
        if (!fs::exists(mmapsDir))
            return nullptr;

        char mapName[16];
        std::snprintf(mapName, sizeof(mapName), "%03u.mmap", mapId);
        fs::path const paramsFile = mmapsDir / mapName;

        FILE* file = std::fopen(paramsFile.string().c_str(), "rb");
        if (!file)
            return nullptr;
        dtNavMeshParams params;
        bool const ok = std::fread(&params, sizeof(dtNavMeshParams), 1, file) == 1;
        std::fclose(file);
        if (!ok)
            return nullptr;

        dtNavMesh* mesh = dtAllocNavMesh();
        if (!mesh)
            return nullptr;
        if (mesh->init(&params) != DT_SUCCESS)
        {
            dtFreeNavMesh(mesh);
            return nullptr;
        }

        std::shared_ptr<dtNavMesh> navMesh(mesh,
                                           [](dtNavMesh* m) { dtFreeNavMesh(m); });

        // Add every tile present for this map: "{mapId:03}XXYY.mmtile".
        char prefix[8];
        std::snprintf(prefix, sizeof(prefix), "%03u", mapId);
        uint32_t loaded = 0;
        for (auto const& entry : fs::directory_iterator(mmapsDir))
        {
            if (!entry.is_regular_file() || entry.path().extension() != ".mmtile")
                continue;
            std::string const stem = entry.path().stem().string();
            if (stem.rfind(prefix, 0) != 0)  // not this map's tile
                continue;
            if (AddTileFromFile(navMesh.get(), entry.path()))
                ++loaded;
        }

        if (loaded == 0)
            return nullptr;
        return navMesh;
    }

    namespace
    {
        namespace CP = Acore::CornerPath;

        // PathGenerator's floor for a bot (CreateFilter)
        void SetBotFloor(dtQueryFilter& filter)
        {
            filter.setIncludeFlags(NAV_GROUND | NAV_WATER | MMAP::NAV_MOVING_FLOORS);
            filter.setExcludeFlags(NAV_MAGMA | NAV_SLIME | NAV_GROUND_STEEP);
        }

        // PathGenerator's place rule: the low box first, then the high one, at most CORNER_PATH_PLACE_YARDS off
        bool PlaceOn(dtNavMeshQuery const& query, dtQueryFilter const& filter, float x, float y, float z,
                     CP::Place& place)
        {
            float const point[3] = { y, z, x };
            float extents[3] = { 3.0f, 5.0f, 3.0f };
            for (int box = 0; box < 2; ++box)
            {
                place.ref = CP::NearestPlace(query, point, extents, filter, place.pos);
                if (place.ref)
                    return dtVdist(place.pos, point) <= CORNER_PATH_PLACE_YARDS;

                extents[1] = 50.0f;
            }
            return false;
        }

        // The ground's height at t of a piece from its cut points, the ends' line without them
        float PieceHeight(std::vector<std::pair<double, double>> const& cuts, double t, float from, float to)
        {
            if (cuts.empty())
                return float(from + t * (double(to) - from));

            std::size_t i = 0;
            while (i < cuts.size() && cuts[i].first < t)
                ++i;

            if (i == 0)
                return float(cuts.front().second);

            if (i == cuts.size())
                return float(cuts.back().second);

            double const span = cuts[i].first - cuts[i - 1].first;
            double const part = span > 0.0 ? (t - cuts[i - 1].first) / span : 1.0;
            return float(cuts[i - 1].second + part * (cuts[i].second - cuts[i - 1].second));
        }

        // The answer's points in WoW order, the start first, stepped as PathGenerator steps a path (a point every
        // SMOOTH_PATH_STEP_SIZE, the mesh's height). No lift and no ground lookup: there is no world here.
        std::vector<G3D::Vector3> WorldPoints(dtNavMesh const& mesh, CP::Answer const& answer)
        {
            std::vector<G3D::Vector3> points;
            if (answer.points.empty())
                return points;

            float const* first = answer.points.front().pos;
            points.emplace_back(first[2], first[0], first[1]);
            for (std::size_t i = 0; i + 1 < answer.points.size(); ++i)
            {
                CP::PathPoint const& from = answer.points[i];
                CP::PathPoint const& to = answer.points[i + 1];
                bool const hop =
                    from.kind == CP::PointKind::CONNECTION_START && to.kind == CP::PointKind::CONNECTION_END;
                if (!hop && from.firstPoly <= to.firstPoly && to.firstPoly < answer.polys.size())
                {
                    Acore::NavHeights::PieceHeights const ground = Acore::NavHeights::Piece(
                        mesh, from.pos, to.pos, &answer.polys[from.firstPoly], to.firstPoly - from.firstPoly + 1);
                    uint32_t const steps = uint32_t(std::ceil(ground.mapYards / SMOOTH_PATH_STEP_SIZE));
                    for (uint32_t step = 1; step < steps; ++step)
                    {
                        double const t = double(step) / double(steps);
                        float p[3];
                        dtVlerp(p, from.pos, to.pos, float(t));
                        points.emplace_back(p[2], p[0], PieceHeight(ground.cuts, t, from.pos[1], to.pos[1]));
                    }
                }

                points.emplace_back(to.pos[2], to.pos[0], to.pos[1]);
            }
            return points;
        }
    }

    RouteResult Route(dtNavMesh const* mesh, uint32_t mapId,
                      float sx, float sy, float sz,
                      float tx, float ty, float tz)
    {
        RouteResult out;
        if (!mesh)
            return out;
        out.built = true;

        std::unique_ptr<dtNavMeshQuery, void (*)(dtNavMeshQuery*)> query(dtAllocNavMeshQuery(), dtFreeNavMeshQuery);
        if (!query || dtStatusFailed(query->init(mesh, 4096)))
        {
            out.failureReason = "no query";
            return out;
        }

        dtQueryFilter floor;
        SetBotFloor(floor);
        CP::Pieces const pieces = CP::BuildPieces(*mesh, floor);
        CP::Rims const rims = CP::BuildRims(*mesh);

        CP::Settings settings;
        settings.filter = &floor;
        settings.waterFlags = NAV_WATER;
        settings.waterEntryPenalty = CORNER_PATH_WATER_ENTRY_YARDS;
        settings.waterRule = CP::WaterRule::FLAT;
        settings.maxNodes = CORNER_PATH_MAX_NODES;

        // The no-go volumes as walls, magma the last ask's, as a bot's route has them (no run wing)
        CP::Walls walls;
        CP::Pieces magmaPieces;
        if (DcNavPenaltyRegistry::HasVolumes(mapId, ""))
        {
            walls.wall = [mapId](float const* c)
            { return DcNavPenaltyRegistry::IsInsideRegion(mapId, c[2], c[0], c[1], ""); };
            walls.spare = NAV_MAGMA;
            walls.sparePieces = [mesh, &floor, &magmaPieces]
            {
                dtQueryFilter spared = floor;
                spared.setExcludeFlags(NAV_SLIME | NAV_GROUND_STEEP);
                spared.setIncludeFlags(floor.getIncludeFlags() | NAV_MAGMA);
                magmaPieces = CP::BuildPieces(*mesh, spared);
                return &magmaPieces;
            };
        }

        CP::Place from;
        CP::Place goal;
        if (!PlaceOn(*query, floor, sx, sy, sz, from))
        {
            out.startFarFromPoly = true;
            out.failureReason = "bot off navmesh (start too far from the floor)";
            return out;
        }

        CP::Answer answer;
        if (PlaceOn(*query, floor, tx, ty, tz, goal))
            answer = CP::FindPath(*mesh, settings, walls, from, goal, &pieces, &rims);

        G3D::Vector3 const start(sx, sy, sz);
        G3D::Vector3 const target(tx, ty, tz);
        out.reachable = answer.status == CP::Status::FOUND && answer.points.size() >= 2;
        out.corridorComplete = out.reachable;

        // No way: ChunkedPathfinder's second ask, for the floor nearest the target, walked when it gains ground
        if (!out.reachable)
        {
            CP::Region region;
            region.centre[0] = ty;
            region.centre[1] = tz;
            region.centre[2] = tx;
            region.greatest = 8.0;
            region.below = 4.0;
            region.above = 4.0;
            answer = CP::FindRegion(*mesh, settings, walls, from, region, &pieces, &rims);
            if ((answer.status == CP::Status::FOUND || answer.status == CP::Status::SHORT) && answer.points.size() >= 2)
            {
                G3D::Vector3 const end = WorldPoints(*mesh, answer).back();
                out.reachable = (start - target).length() - (end - target).length() >= 1.5f;
            }
        }

        if (!out.reachable)
        {
            out.failureReason = "no navigable route";
            return out;
        }

        out.points = WorldPoints(*mesh, answer);
        out.pointCount = static_cast<uint32_t>(out.points.size());
        for (std::size_t i = 1; i < out.points.size(); ++i)
        {
            G3D::Vector3 const& a = out.points[i - 1];
            G3D::Vector3 const& b = out.points[i];
            float const dx = b.x - a.x;
            float const dy = b.y - a.y;
            out.routeLength2d += std::sqrt(dx * dx + dy * dy);
            out.maxStepZ = std::max(out.maxStepZ, std::fabs(b.z - a.z));
        }
        return out;
    }

    bool NearestPoint(dtNavMesh const* mesh,
                      float x, float y, float z,
                      float hExtent, float vExtent, G3D::Vector3& out,
                      unsigned short includeFlags)
    {
        if (!mesh)
            return false;

        dtNavMeshQuery* query = dtAllocNavMeshQuery();
        if (!query)
            return false;

        bool found = false;
        if (dtStatusSucceed(query->init(mesh, 4096)))
        {
            dtQueryFilter filter;
            filter.setIncludeFlags(includeFlags);  // default: any navigable poly
            filter.setExcludeFlags(0);

            // Detour coordinate order is {y, z, x}.
            float const pt[3]  = { y, z, x };
            float const ext[3] = { hExtent, vExtent, hExtent };
            dtPolyRef ref = 0;
            float nearest[3] = { 0, 0, 0 };
            if (dtStatusSucceed(query->findNearestPoly(pt, ext, &filter, &ref, nearest)) && ref)
            {
                out = G3D::Vector3(nearest[2], nearest[0], nearest[1]);  // back to WoW {x,y,z}
                found = true;
            }
        }

        dtFreeNavMeshQuery(query);
        return found;
    }
}
