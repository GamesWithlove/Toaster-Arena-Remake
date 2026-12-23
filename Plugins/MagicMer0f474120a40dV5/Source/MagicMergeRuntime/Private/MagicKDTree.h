// Copyright 2025 Jacob Kostenick, All rights reserved.
#pragma once
#include "CoreMinimal.h"
#include <algorithm>
#include <vector>
#include <numeric>

//adapted and modified (heavily) from https://github.com/gishi523/kd-tree - MIT License
//MIT License
//
//Copyright(c) 2017 gishi523
//
//Permission is hereby granted, free of charge, to any person obtaining a copy
//of this software and associated documentation files(the "Software"), to deal
//in the Software without restriction, including without limitation the rights
//to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
//copies of the Software, and to permit persons to whom the Software is
//furnished to do so, subject to the following conditions :
//
//The above copyright notice and this permission notice shall be included in all
//copies or substantial portions of the Software.
//
//THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
//AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
//OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
//SOFTWARE.

//////////////////////////////////////////////////////////////////////////////////////////////////////////

// dimension of space, FVector is xyz so 3
static constexpr int32 SpaceDim = 3;

struct FMagicKDNode
{
	int32 Index;           // index to the original point
	FMagicKDNode* Next[2]; // pointers to the child nodes
	int32 Axis;            // dimension's Axis

	FMagicKDNode()
		: Index(-1)
		  , Axis(-1)
	{
		Next[0] = Next[1] = nullptr;
	}
};

class FMagicKDTree
{
	public:
		static TSharedPtr<FMagicKDTree> FromPoints(const TArray<FVector3f>& Points)
		{
			return MakeShareable<FMagicKDTree>(new FMagicKDTree(Points));
		}

		static TSharedPtr<FMagicKDTree> FromRefSkel(const FReferenceSkeleton& RefSkel)
		{
			TArray<FVector3f> BoneLocs;
			for(int32 BoneIdex = 0; BoneIdex < RefSkel.GetNum(); BoneIdex++)
			{
				BoneLocs.Add(static_cast<FVector3f>(RefSkel.GetRefBonePose()[BoneIdex].GetLocation()));
			}
			return FromPoints(BoneLocs);
		}

		explicit FMagicKDTree(const TArray<FVector3f>& Points) : RootNode(nullptr)
		{
			Build(Points);
		}

		~FMagicKDTree()
		{
			Clear();
		}

	private:
		void Build(const TArray<FVector3f>& InPoints)
		{
			Clear();
			Points = InPoints;
			TArray<int32> Indices;
			Indices.SetNumUninitialized(Points.Num());
			for (int32 Idx = 0; Idx < Points.Num(); Idx++)
			{
				Indices[Idx] = Idx;
			}
			RootNode = BuildRecursive(Indices.GetData(), Points.Num(), 0);
		}

	public:
		void Clear()
		{
			ClearRecursive(RootNode);
			RootNode = nullptr;
			Points.Empty();
		}

		/** 
			Searches the nearest neighbor.
		*/
		int32 NearestNeighborSearch(const FVector3f& Query, double* MinDist = nullptr) const
		{
			return KNearestNeighborSearch(Query, 1)[0];
		}

		/** 
			Searches K-nearest neighbors.
		*/
		TArray<int32> KNearestNeighborSearch(const FVector3f& Query, int32 K) const
		{
			KnnQueue Queue(K);
			KNearestNeighborSearchRecursive(Query, RootNode, Queue, K);

			TArray<int32> Indices;
			Indices.SetNumUninitialized(Queue.Size());
			for (size_t Idx = 0; Idx < Queue.Size(); Idx++)
			{
				Indices[Idx] = Queue[Idx].second;
			}

			return Indices;
		}

		/** 
			Searches neighbors within Radius.
		*/
		TArray<int32> RadiusSearch(const FVector3f& Query, double Radius) const
		{
			TArray<int32> Indices;
			RadiusSearchRecursive(Query, RootNode, Indices, Radius);
			return Indices;
		}

	private:
		class KnnQueue
		{
			public:
				KnnQueue() = delete;
				KnnQueue(size_t InBound) : Bound(InBound) { Elements.reserve(InBound + 1); };

				void Push(const std::pair<double, int32>& InVal)
				{
					//kinda ugly but i dont feel like converting this to TPair/Tmap
					auto it = std::find_if
					(
						std::begin(Elements)
						, std::end(Elements)
						, [&](const std::pair<double, int32>& Elem)
						{
							return std::less<std::pair<double, int32>>()(InVal, Elem);
						}
					);

					Elements.insert(it, InVal);

					if (Elements.size() > Bound)
					{
						Elements.resize(Bound);
					}
				}

				const std::pair<double, int32>& Back() const { return Elements.back(); };
				const std::pair<double, int32>& operator[](size_t index) const { return Elements[index]; }
				size_t Size() const { return Elements.size(); }

			private:
				size_t Bound;
				std::vector<std::pair<double, int32>> Elements;
		};

		/** 
			Builds K-d tree recursively.
		*/
		FMagicKDNode* BuildRecursive(int32* Indices, int32 NumPoints, int32 Depth)
		{
			if (NumPoints <= 0)
			{
				return nullptr;
			}

			const int32 Axis = Depth % SpaceDim;
			const int32 Mid = (NumPoints - 1) / 2;

			std::nth_element
			(
				Indices
				, Indices + Mid
				, Indices + NumPoints
				, [&](int32 lhs, int32 rhs)
				{
					return Points[lhs][Axis] < Points[rhs][Axis];
				}
			);

			FMagicKDNode* Node = new FMagicKDNode();
			Node->Index = Indices[Mid];
			Node->Axis = Axis;

			Node->Next[0] = BuildRecursive(Indices, Mid, Depth + 1);
			Node->Next[1] = BuildRecursive(Indices + Mid + 1, NumPoints - Mid - 1, Depth + 1);

			return Node;
		}

		/** 
			Clears K-d tree recursively.
		*/
		void ClearRecursive(FMagicKDNode* Node)
		{
			if (Node == nullptr)
			{
				return;
			}

			if (Node->Next[0])
			{
				ClearRecursive(Node->Next[0]);
			}

			if (Node->Next[1])
			{
				ClearRecursive(Node->Next[1]);
			}

			delete Node;
		}

		/** 
			Validates K-d tree recursively.
		*/
		void ValidateRecursive(const FMagicKDNode* Node, int32 Depth) const
		{
			if (Node == nullptr)
			{
				return;
			}

			const int32 Axis = Node->Axis;
			const FMagicKDNode* Node0 = Node->Next[0];
			const FMagicKDNode* Node1 = Node->Next[1];

			if (Node0 && Node1)
			{
				checkf(0, TEXT("Node0 && Node1"))
			}

			if (Node0)
			{
				ValidateRecursive(Node0, Depth + 1);
			}


			if (Node1)
			{
				ValidateRecursive(Node1, Depth + 1);
			}
		}

		static double GetDistance(const FVector3f& P1, const FVector3f& P2)
		{
			//this does sqrt already
			return FVector3f::Distance(P1, P2);
		}

		/** 
			Searches the nearest neighbor recursively.
		*/
		void NearestNeighborSearchRecursive(const FVector3f& Query, const FMagicKDNode* Node, int32* Guess, double* MinDist) const
		{
			if (Node == nullptr)
			{
				return;
			}

			const FVector3f& Train = Points[Node->Index];

			const double Distance = GetDistance(Query, Train);
			if (Distance < *MinDist)
			{
				*MinDist = Distance;
				*Guess = Node->Index;
			}

			const int32 Axis = Node->Axis;
			const int32 Direction = Query[Axis] < Train[Axis] ? 0 : 1;
			NearestNeighborSearchRecursive(Query, Node->Next[Direction], Guess, MinDist);

			const double Diff = fabs(Query[Axis] - Train[Axis]);
			if (Diff < *MinDist)
			{
				NearestNeighborSearchRecursive(Query, Node->Next[!Direction], Guess, MinDist);
			}
		}

		/** 
			Searches K-nearest neighbors recursively.
		*/
		void KNearestNeighborSearchRecursive(const FVector3f& Query, const FMagicKDNode* Node, KnnQueue& Queue, int32 K) const
		{
			if (Node == nullptr)
			{
				return;
			}

			const FVector3f& Train = Points[Node->Index];

			const double Distance = GetDistance(Query, Train);

			std::pair<double, int32> Pair(Distance, Node->Index);
			Queue.Push(Pair);

			const int32 Axis = Node->Axis;
			const int32 Direction = Query[Axis] < Train[Axis] ? 0 : 1;
			KNearestNeighborSearchRecursive(Query, Node->Next[Direction], Queue, K);

			const double Diff = fabs(Query[Axis] - Train[Axis]);
			if ((int32)Queue.Size() < K || Diff < Queue.Back().first)
			{
				KNearestNeighborSearchRecursive(Query, Node->Next[!Direction], Queue, K);
			}
		}

		/**
			Searches neighbors within Radius.
		*/
		void RadiusSearchRecursive(const FVector3f& Query, const FMagicKDNode* Node, TArray<int32>& Indices, double Radius) const
		{
			if (Node == nullptr)
			{
				return;
			}

			const FVector3f& Train = Points[Node->Index];

			const double Distance = GetDistance(Query, Train);
			if (Distance < Radius)
			{
				Indices.Add(Node->Index);
			}

			const int32 Axis = Node->Axis;
			const int32 Direction = Query[Axis] < Train[Axis] ? 0 : 1;
			RadiusSearchRecursive(Query, Node->Next[Direction], Indices, Radius);

			const double Diff = FMath::Abs(Query[Axis] - Train[Axis]);
			if (Diff < Radius)
			{
				RadiusSearchRecursive(Query, Node->Next[!Direction], Indices, Radius);
			}
		}

		FMagicKDNode* RootNode;
		TArray<FVector3f> Points;
};
