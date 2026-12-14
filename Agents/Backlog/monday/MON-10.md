# MON-10 · sound 문서의 wav 경로를 콘텐츠 루트 기준으로

```
상태: 대기
크기: S
선행: ALI-03
담당:
```

## 무엇을

`Engine/Audio/SynthAudio.cpp` 의 `Load()` 는 sound 문서의 `variations[].asset`(wav)을
`fs::Join(fs::ParentPath(path), asset)` — **sound 문서의 폴더 기준**으로 읽는다.
ALI-03 이 정한 애셋 참조 규칙은 **콘텐츠 루트 기준**(project.yaml 폴더 + contentRoot)이다.
Audio 가 이 규칙을 따르게 한다.

## 왜

`alice check --assets` 는 규칙대로(콘텐츠 루트 기준) wav 의 실재를 본다. 실행기는 문서 폴더 기준으로
연다. 그래서 `sounds/jump.sound.yaml` 이 `asset: sounds/jump.wav` 를 가리키면 check 는 통과하고
게임에서는 `sounds/sounds/jump.wav` 를 찾아 소리가 안 난다. 반대로 `asset: jump.wav` 라고 쓰면
게임에서는 나지만 check 가 `asset.ref.missing` 을 낸다. "check 는 통과했는데 게임에서는 안 된다" 를
막으려고 ALI-03 이 해석을 `asset::ResolveAssetRef` 하나로 모았는데, Audio 만 그 밖에 남았다.
지금 wav 를 쓰는 콘텐츠가 없어 드러나지 않았다(Docs/ASSET_PIPELINE.md "알려진 어긋남").

## 완료 기준

- [ ] Audio 가 sound 문서를 열 때 콘텐츠 루트를 안다(공개 헤더 변경 — 인터페이스 변경 이슈를 연다)
- [ ] wav 경로를 `asset::ResolveAssetRef` 로 푼다. 직접 `Join(ParentPath(...))` 하지 않는다
- [ ] 테스트: 하위 폴더의 sound 문서가 콘텐츠 루트 기준 wav 를 찾는다. 해석을 문서 폴더 기준으로
      되돌리면 빨개진다
- [ ] 같은 콘텐츠에서 `alice check --assets` 와 실행기가 같은 wav 를 고른다
- [ ] Docs/ASSET_PIPELINE.md 의 "알려진 어긋남" 에서 이 항목을 지운다

## 건드리는 파일

```
Engine/Audio/SynthAudio.*  Engine/Play/Game.*(호출부)  Engine/Tests/  Docs/ASSET_PIPELINE.md
```

## 건드리면 안 되는 것

`Engine/Asset/AssetRef.*` 의 해석 순서 — 규칙을 바꿀 일이면 Alice 에게 먼저 묻는다.

## 참고

- MON-09 는 MON-08 결과에 "애니메이션(스켈레톤을 GPU 로)" 으로 예고되어 있어 이 항목은 MON-10 을 쓴다.
