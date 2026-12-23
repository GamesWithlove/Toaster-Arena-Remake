// Copyright 2025 Jacob Kostenick, All rights reserved.

#pragma once
#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "Engine/DataAsset.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Serialization/ArchiveLoadCompressedProxy.h"
#include "Serialization/ArchiveSaveCompressedProxy.h"
#include "Serialization/BufferArchive.h"
#include "Animation/MorphTarget.h"
#include "Serialization/MemoryReader.h"
#include "MagicMergeMorphData.generated.h"

class FMagicMergeSerializer
{
	public:
		template <typename T>
		static void DeserializeThing(const TArray<uint8>& Bytes, T& Thing)
		{
			FArchiveLoadCompressedProxy Decompressor = FArchiveLoadCompressedProxy(Bytes, NAME_Oodle);

			FBufferArchive Decompressed;
			Decompressor << Decompressed;
			FMemoryReader FromBinary = FMemoryReader(Decompressed, true);
			FromBinary.Seek(0);

			FromBinary << Thing;

			Decompressor.FlushCache();
			Decompressor.Close();

			Decompressed.Empty();
			Decompressed.Close();
		}

		template <typename T>
		static void SerializeThing(TArray<uint8>& Dest, T& Thing)
		{
			Dest.Empty();
			FBufferArchive Binary;
			Binary.ArPortFlags |= PPF_Duplicate;
			Binary.SetIsPersistent(true);
			Binary << Thing;

			TArray<uint8> Compressed;
			FArchiveSaveCompressedProxy Compressor = FArchiveSaveCompressedProxy(Dest, NAME_Oodle);
			Compressor << Binary;
			Compressor.Flush();
			Binary.FlushCache();
			Binary.Close();
		}
};

USTRUCT()
struct MAGICMERGERUNTIME_API FMagicMergeMorphDelta
{
	GENERATED_BODY()

	FMagicMergeMorphDelta()
	{
		PositionDelta = FVector3f::Zero();
		TangentZDelta = FVector3f::Zero();
		SourceIdx = 0;
	}

	FMagicMergeMorphDelta(const FVector3f& Pos, const FVector3f& Tan, const uint32 Source)
	{
		PositionDelta = Pos;
		TangentZDelta = Tan;
		SourceIdx = Source;
	}

	FMagicMergeMorphDelta(const FMorphTargetDelta& D);

	UPROPERTY()
	FVector3f PositionDelta;

	UPROPERTY()
	FVector3f TangentZDelta;

	UPROPERTY()
	uint32 SourceIdx;

	FMorphTargetDelta ToDelta() const;

	FORCEINLINE friend FArchive& operator<<(FArchive& Ar, FMagicMergeMorphDelta& D)
	{
		Ar << D.PositionDelta;
		Ar << D.TangentZDelta;
		Ar << D.SourceIdx;
		return Ar;
	}
};

USTRUCT()
struct MAGICMERGERUNTIME_API FMagicMergeMorphLodModel
{
	GENERATED_BODY()

	public:
		FMagicMergeMorphLodModel()
		{
			NumVertices = 0;
			NumBaseMeshVerts = 0;
		}

		FMagicMergeMorphLodModel(const FMorphTargetLODModel& LodModel);
		FMagicMergeMorphLodModel(const TArray<FMorphTargetDelta>& Verts, const int32 BaseMeshVerts, const TArray<int32>& Sections);

		/** vertex data for a single LOD morph mesh */
		UPROPERTY()
		TArray<FMagicMergeMorphDelta> Vertices;

		/** Number of elements in Vertices array. */
		UPROPERTY(VisibleAnywhere, Category = "Magic Merge")
		int32 NumVertices;

		/** number of original verts in the base mesh */
		UPROPERTY(VisibleAnywhere, Category = "Magic Merge")
		int32 NumBaseMeshVerts;

		/** list of sections this morph is used */
		UPROPERTY(VisibleAnywhere, Category = "Magic Merge")
		TArray<int32> SectionIndices;

		FMorphTargetLODModel ToLodModel() const;

		FORCEINLINE friend FArchive& operator<<(FArchive& Ar, FMagicMergeMorphLodModel& LM)
		{
			Ar << LM.Vertices;
			Ar << LM.NumVertices;
			Ar << LM.NumBaseMeshVerts;
			Ar << LM.SectionIndices;
			return Ar;
		}
};

USTRUCT(BlueprintType)
struct MAGICMERGERUNTIME_API FMagicMergeMorphTarget
{
	GENERATED_BODY()

	public:
		FMagicMergeMorphTarget()
		{
			MorphName = NAME_None;
		}

		FMagicMergeMorphTarget(const TObjectPtr<UMorphTarget>& Target);

		UPROPERTY(VisibleAnywhere, Category = "Magic Merge")
		TArray<FMagicMergeMorphLodModel> LodModels;

		UPROPERTY(VisibleAnywhere, Category = "Magic Merge")
		FName MorphName;

		UMorphTarget* ToMorphTarget(USkeletalMesh* Mesh) const;
		void ToMorphTarget(UMorphTarget* EmptyTarget, USkeletalMesh* Mesh) const;

		TMap<int32, const FMagicMergeMorphDelta*> GetSourceIndexToDelta(const int32 LodIdx) const;
		const FMagicMergeMorphDelta* GetMorphTargetDelta(int32 LODIndex, int32& OutNumDeltas) const;

		/** Serializer. */
		FORCEINLINE friend FArchive& operator<<(FArchive& Ar, FMagicMergeMorphTarget& M)
		{
			Ar << M.LodModels;
			Ar << M.MorphName;
			return Ar;
		}
};

/**
 * Morph target vertex data is not present in cooked builds anymore in UE5, using this to store runtime data that we need to operate on morphs in a packaged game
 * SEE: FUE5PrivateFrostyStreamObjectVersion::StripMorphTargetSourceDataForCookedBuilds
 */
UCLASS(BlueprintType, Category="Magic Merge")
class MAGICMERGERUNTIME_API UMagicMergeMorphData : public UDataAsset
{
	GENERATED_BODY()

	public:
		TMap<FName, FMagicMergeMorphTarget>& GetMorphs();

		virtual void BeginDestroy() override
		{
			Super::BeginDestroy();
			this->FreeRuntimeDataMemory();
		}

		void EnsureDataLoaded();

		UFUNCTION(Blueprintable, Category = "Magic Merge")
		void FreeRuntimeDataMemory()
		{
			this->Morphs.Empty();
		}

		//the mesh that we are mapped to, this is usually the body mesh in the case we are copying morphs to close
		UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Magic Merge")
		TSoftObjectPtr<USkeletalMesh> SourceMesh;

#if WITH_EDITOR
		static UMagicMergeMorphData* CreateAssetFromMesh(USkeletalMesh* Mesh);
		void Regenerate();

	private:
		static void Init(UMagicMergeMorphData* Data, USkeletalMesh* Mesh);
#endif

	private:
		UPROPERTY()
		TArray<uint8> Data;


		UPROPERTY(Transient)
		TMap<FName, FMagicMergeMorphTarget> Morphs;
};
