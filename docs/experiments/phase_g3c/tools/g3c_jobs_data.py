"""Lines, instructions and reference transcript of the A/B."""
LINES = ["문을 열어 주세요. 여기 누가 갇혀 있어요.",
         "이 지역은 위험하니까 조심해서 따라와.",
         "밸브를 잠그지 않으면 삼 분 안에 물이 차오를 거예요.",
         "드디어 찾았다! 잃어버린 열쇠가 여기 있었네.",
         "미안해. 그때 너를 두고 가는 게 아니었어.",
         "오늘 밤 안에 등대까지 가야 합니다.",
         "잠깐만요, 방금 무슨 소리 들리지 않았어요?",
         "보급품은 창고 북쪽 선반에 정리해 두었습니다."]
EMOTION_LINES = [0, 1, 4, 6]
EMOTIONS = {  # key -> (ko, en, zh)
    "angry": ("몹시 화난 목소리로 말해 주세요.", "Speak in a very angry tone.", "请用非常生气的语气说。"),
    "sad": ("슬프고 울먹이는 목소리로 말해 주세요.", "Speak in a sad, tearful voice.", "请用悲伤难过的语气说。"),
    "happy": ("아주 기쁘고 들뜬 목소리로 말해 주세요.", "Speak in a very happy and excited tone.", "请用非常开心兴奋的语气说。"),
    "whisper": ("속삭이듯 작게 말해 주세요.", "Whisper this very quietly.", "请用很小声的耳语说。"),
    "fear": ("겁에 질려 떨리는 목소리로 말해 주세요.", "Speak in a frightened, trembling voice.", "请用害怕颤抖的语气说。")}
REF_TEXT = "안녕하세요. 오늘도 좋은 하루예요."
DESIGN = "A calm adult woman, warm clear voice, standard Seoul Korean, studio recording."
