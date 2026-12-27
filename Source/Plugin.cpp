#include <juce_audio_utils/juce_audio_utils.h>

static const char* NOMBRES[] = { "Graves (bombo)", "Medios (caja, tambora)", "Agudos (güira, platos)" };
static const juce::Colour COLORES[] = { juce::Colour(0xffff5a36), juce::Colour(0xffffc233), juce::Colour(0xff27d3c3) };

struct Golpe { int inicio; int tipo; };
struct Clon { juce::AudioBuffer<float> audio; std::vector<Golpe> golpes; double sr = 44100; };

// Divide la pista en tramos contiguos (uno por golpe): sumados, son el original
static void analizar(Clon& c)
{
    const int n = c.audio.getNumSamples(), paso = 256;
    const int minimo = (int) (c.sr * 0.06), margen = (int) (c.sr * 0.003);
    float media = 0; int ultimo = -minimo;
    c.golpes = { { 0, 1 } };
    for (int i = 0; i + paso <= n; i += paso)
    {
        const float e = c.audio.getRMSLevel(0, i, paso);
        if (e > 0.02f && e > media * 1.8f && i - ultimo >= minimo)
        {
            const float* d = c.audio.getReadPointer(0);
            const float a = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * 150.0f / (float) c.sr);
            float lp = 0, grave = 0, total = 0; int cruces = 0;
            const int fin = juce::jmin(n, i + (int) (c.sr * 0.04));
            for (int k = i + 1; k < fin; ++k)
            {
                lp += a * (d[k] - lp);
                grave += lp * lp; total += d[k] * d[k];
                cruces += (d[k] >= 0) != (d[k - 1] >= 0);
            }
            const float hz = cruces * (float) c.sr / (2.0f * juce::jmax(1, fin - i));
            const int tipo = grave > total * 0.4f ? 0 : (hz > 3500.0f ? 2 : 1);
            c.golpes.push_back({ juce::jmax(0, i - margen), tipo });
            ultimo = i;
        }
        media = media * 0.85f + e * 0.15f;
    }
}

class Clondrums : public juce::AudioProcessor
{
public:
    juce::AudioParameterFloat* vol[3];
    juce::AudioParameterFloat* variacion;
    juce::AudioParameterFloat* extra[3][3];   // paneo, afinación, ataque
    juce::AudioParameterBool* solo[3];
    juce::AudioParameterBool* mudo[3];
    std::shared_ptr<Clon> clon;
    juce::SpinLock candado;
    juce::File archivo;

    Clondrums() : AudioProcessor(BusesProperties().withOutput("Salida", juce::AudioChannelSet::stereo(), true))
    {
        const char* ids[] = { "grave", "medio", "agudo" };
        for (int t = 0; t < 3; ++t)
            addParameter(vol[t] = new juce::AudioParameterFloat({ ids[t], 1 }, NOMBRES[t], -60.0f, 12.0f, 0.0f));
        for (int t = 0; t < 3; ++t)
        {
            const juce::String id(ids[t]);
            auto flot = [this](const juce::String& i, float a, float b, float d) {
                auto* x = new juce::AudioParameterFloat({ i, 1 }, i, a, b, d); addParameter(x); return x; };
            extra[t][0] = flot(id + "_pan", -1.0f, 1.0f, 0.0f);
            extra[t][1] = flot(id + "_tune", -12.0f, 12.0f, 0.0f);
            extra[t][2] = flot(id + "_atk", 0.0f, 50.0f, 0.0f);
            addParameter(solo[t] = new juce::AudioParameterBool({ id + "_solo", 1 }, id + " solo", false));
            addParameter(mudo[t] = new juce::AudioParameterBool({ id + "_mudo", 1 }, id + " mudo", false));
        }
        addParameter(variacion = new juce::AudioParameterFloat({ "var", 1 }, "Variacion (dB)", 0.0f, 6.0f, 0.0f));
    }

    bool cargar(const juce::File& f)
    {
        juce::AudioFormatManager formatos; formatos.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r(formatos.createReaderFor(f));
        if (r == nullptr || r->lengthInSamples > r->sampleRate * 900) return false;
        auto c = std::make_shared<Clon>();
        const int n = (int) r->lengthInSamples;
        juce::AudioBuffer<float> original(2, n);
        r->read(&original, 0, n, 0, true, true);
        c->sr = getSampleRate() > 0 ? getSampleRate() : r->sampleRate;
        if (c->sr == r->sampleRate) c->audio = std::move(original);   // copia exacta
        else
        {
            const double razon = r->sampleRate / c->sr;
            c->audio.setSize(2, (int) (n / razon));
            for (int ch = 0; ch < 2; ++ch)
            {
                juce::LagrangeInterpolator interp;
                interp.process(razon, original.getReadPointer(ch), c->audio.getWritePointer(ch),
                               c->audio.getNumSamples(), n, 0);
            }
        }
        analizar(*c);
        const juce::SpinLock::ScopedLockType l(candado);
        clon = c; archivo = f;
        return true;
    }

    void prepareToPlay(double sr, int) override
    {
        if (clon != nullptr && clon->sr != sr) cargar(juce::File(archivo));
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        buf.clear();
        const juce::SpinLock::ScopedTryLockType l(candado);
        auto* cabezal = getPlayHead();
        if (! l.isLocked() || clon == nullptr || cabezal == nullptr) return;
        const auto pos = cabezal->getPosition();
        if (! pos || ! pos->getIsPlaying()) return;
        const auto t0 = pos->getTimeInSamples().orFallback(0);
        const auto& g = clon->golpes;
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            const auto t = t0 + i;
            if (t < 0 || t >= clon->audio.getNumSamples()) continue;
            auto it = std::upper_bound(g.begin(), g.end(), t,
                [](juce::int64 x, const Golpe& h) { return x < h.inicio; });
            const int k = (int) (it - g.begin()) - 1;
            // variación repetible: el mismo golpe suena igual en cada pasada
            const float azar = juce::Random(k * 7919 + 1).nextFloat() * 2.0f - 1.0f;
            const int tp = g[(size_t) k].tipo, ini = g[(size_t) k].inicio;
            const int fin = k + 1 < (int) g.size() ? g[(size_t) k + 1].inicio : clon->audio.getNumSamples();
            const bool haySolo = solo[0]->get() || solo[1]->get() || solo[2]->get();
            if (mudo[tp]->get() || (haySolo && ! solo[tp]->get())) continue;
            const float db = vol[tp]->get() + azar * variacion->get();
            float gan = db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain(db);
            const float atk = extra[tp][2]->get() * 0.001f * (float) clon->sr;
            if (atk > 0) gan *= juce::jmin(1.0f, (float) (t - ini) / atk);
            // afinación: leer el golpe más rápido o más lento (0 = muestra original)
            const double leer = ini + (double) (t - ini) * std::pow(2.0, extra[tp][1]->get() / 12.0);
            const int i0 = (int) leer;
            if (i0 >= fin) continue;
            const float f = (float) (leer - i0), pan = extra[tp][0]->get();
            for (int ch = 0; ch < buf.getNumChannels(); ++ch)
            {
                float x = clon->audio.getSample(ch, i0);
                if (f > 0 && i0 + 1 < fin) x += f * (clon->audio.getSample(ch, i0 + 1) - x);
                buf.setSample(ch, i, x * gan * juce::jmin(1.0f, ch == 0 ? 1.0f - pan : 1.0f + pan));
            }
        }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Clondrums VST"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& d) override
    {
        juce::XmlElement x("CLONDRUMS");
        x.setAttribute("archivo", archivo.getFullPathName());
        for (int t = 0; t < 3; ++t) x.setAttribute("v" + juce::String(t), vol[t]->get());
        for (auto* par : getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*>(par))
                x.setAttribute(r->getParameterID(), r->getValue());
        juce::String tipos;
        if (clon != nullptr) for (auto& g : clon->golpes) tipos << g.tipo;
        x.setAttribute("tipos", tipos);
        copyXmlToBinary(x, d);
    }
    void setStateInformation(const void* d, int tam) override
    {
        auto x = getXmlFromBinary(d, tam);
        if (x == nullptr) return;
        for (auto* par : getParameters())
            if (auto* r = dynamic_cast<juce::RangedAudioParameter*>(par))
                r->setValueNotifyingHost((float) x->getDoubleAttribute(r->getParameterID(), r->getDefaultValue()));
        const juce::File f(x->getStringAttribute("archivo"));
        const auto tipos = x->getStringAttribute("tipos");
        if (f.existsAsFile() && cargar(f) && tipos.length() == (int) clon->golpes.size())
            for (int i = 0; i < tipos.length(); ++i) clon->golpes[(size_t) i].tipo = juce::jlimit(0, 2, tipos[i] - '0');
    }
};

class Editor : public juce::AudioProcessorEditor
{
    Clondrums& p;
    juce::TextButton abrir, exacta;
    juce::Slider s[4];
    std::unique_ptr<juce::SliderParameterAttachment> uniones[4];
    std::unique_ptr<juce::FileChooser> selector;
    bool arrastrando = false;
    juce::Slider fino[3][3];
    juce::TextButton bSolo[3], bMudo[3];
    std::unique_ptr<juce::SliderParameterAttachment> uFino[3][3];
    std::unique_ptr<juce::ButtonParameterAttachment> uSolo[3], uMudo[3];

    static juce::String u(const char* t) { return juce::String::fromUTF8(t); }
    juce::Rectangle<int> carril(int t) const { return { 370, 80 + t * 130, 610, 120 }; }

    int golpeEn(int x) const
    {
        const auto r = carril(0);
        const auto m = (juce::int64) p.clon->audio.getNumSamples() * (x - r.getX()) / r.getWidth();
        int k = 0;
        while (k + 1 < (int) p.clon->golpes.size() && p.clon->golpes[(size_t) k + 1].inicio <= m) ++k;
        return k;
    }

    // golpe >= 0: un solo sample. golpe < 0: loop completo del grupo, con sus silencios
    juce::File exportar(int grupo, int golpe) const
    {
        const auto& c = *p.clon;
        const int total = c.audio.getNumSamples(), num = (int) c.golpes.size();
        auto fin = [&](int k) { return k + 1 < num ? c.golpes[(size_t) k + 1].inicio : total; };
        const int ini = golpe < 0 ? 0 : c.golpes[(size_t) golpe].inicio;
        const int largo = golpe < 0 ? total : fin(golpe) - ini;
        if (largo <= 0) return {};
        juce::AudioBuffer<float> b(2, largo);
        b.clear();
        for (int k = 0; k < num; ++k)
        {
            const auto h = c.golpes[(size_t) k];
            if (golpe >= 0 ? k != golpe : h.tipo != grupo) continue;
            for (int ch = 0; ch < 2; ++ch)
                b.copyFrom(ch, h.inicio - ini, c.audio, ch, h.inicio, fin(k) - h.inicio);
        }
        // Se guarda en Documentos: el DAW puede seguir usando el archivo
        auto dir = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                       .getChildFile("Clondrums").getChildFile("Exportados");
        dir.createDirectory();
        const char* n[] = { "Graves", "Medios", "Agudos" };
        auto f = dir.getNonexistentChildFile(p.archivo.getFileNameWithoutExtension() + "_" + n[grupo]
                     + (golpe < 0 ? juce::String("_loop") : "_golpe" + juce::String(golpe)), ".wav");
        juce::WavAudioFormat wav;
        auto salida = f.createOutputStream();
        if (salida == nullptr) return {};
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(salida.get(), c.sr, 2, 24, {}, 0));
        if (w == nullptr) return {};
        salida.release();
        return w->writeFromAudioSampleBuffer(b, 0, largo) ? f : juce::File();
    }
public:
    explicit Editor(Clondrums& pr) : AudioProcessorEditor(pr), p(pr)
    {
        addAndMakeVisible(abrir); addAndMakeVisible(exacta);
        abrir.setButtonText(u("Cargar pista"));
        exacta.setButtonText(u("Clonación exacta"));
        abrir.onClick = [this] {
            selector = std::make_unique<juce::FileChooser>("Elige la pista", juce::File(),
                                                          "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg");
            selector->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [this](const juce::FileChooser& fc) {
                    if (fc.getResult().existsAsFile() && ! p.cargar(fc.getResult()))
                        abrir.setButtonText("No se pudo leer");
                    repaint();
                });
        };
        exacta.onClick = [this] {
            for (auto* par : p.getParameters()) par->setValueNotifyingHost(par->getDefaultValue());
        };
        for (int i = 0; i < 4; ++i)
        {
            addAndMakeVisible(s[i]);
            s[i].setTextBoxStyle(juce::Slider::TextBoxRight, false, 55, 20);
            if (i < 3) s[i].setColour(juce::Slider::trackColourId, COLORES[i]);
            uniones[i] = std::make_unique<juce::SliderParameterAttachment>(i < 3 ? *p.vol[i] : *p.variacion, s[i]);
        }
        const char* sufijo[] = { " pan", " st", " ms atq" };
        for (int t = 0; t < 3; ++t)
        {
            for (int j = 0; j < 3; ++j)
            {
                addAndMakeVisible(fino[t][j]);
                fino[t][j].setTextBoxStyle(juce::Slider::TextBoxRight, false, 85, 18);
                uFino[t][j] = std::make_unique<juce::SliderParameterAttachment>(*p.extra[t][j], fino[t][j]);
                fino[t][j].setTextValueSuffix(sufijo[j]);
                fino[t][j].updateText();
            }
            for (auto* bt : { &bSolo[t], &bMudo[t] })
            {
                addAndMakeVisible(*bt);
                bt->setClickingTogglesState(true);
                bt->setColour(juce::TextButton::buttonOnColourId, COLORES[t].darker());
            }
            bSolo[t].setButtonText("S"); bMudo[t].setButtonText("M");
            uSolo[t] = std::make_unique<juce::ButtonParameterAttachment>(*p.solo[t], bSolo[t]);
            uMudo[t] = std::make_unique<juce::ButtonParameterAttachment>(*p.mudo[t], bMudo[t]);
        }
        setSize(1000, 510);
    }
    void resized() override
    {
        abrir.setBounds(20, 20, 160, 34);
        exacta.setBounds(820, 20, 160, 34);
        for (int t = 0; t < 3; ++t)
        {
            const int y = carril(t).getY();
            bSolo[t].setBounds(290, y, 32, 22); bMudo[t].setBounds(326, y, 32, 22);
            s[t].setBounds(20, y + 26, 338, 22);
            for (int j = 0; j < 3; ++j) fino[t][j].setBounds(20, y + 50 + j * 23, 338, 22);
        }
        s[3].setBounds(370, 470, 610, 28);
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff17141f));
        g.setColour(juce::Colours::white);
        g.drawText(u("Arrastra un golpe al DAW, o el nombre del carril para llevar el loop completo"),
                   195, 20, 610, 34, juce::Justification::centred);
        g.drawText(u("Variación (dB)"), 20, 470, 340, 28, juce::Justification::centredLeft);
        for (int t = 0; t < 3; ++t)
        {
            const auto r = carril(t);
            g.setColour(juce::Colour(0xff0c0a12)); g.fillRect(r);
            g.setColour(COLORES[t]);
            g.drawText(u(NOMBRES[t]), 20, r.getY(), 260, 22, juce::Justification::centredLeft);
            if (p.clon == nullptr) continue;
            const int n = p.clon->audio.getNumSamples();
            for (int x = 0; x < r.getWidth(); ++x)
            {
                const int a = (int) ((juce::int64) n * x / r.getWidth());
                const int b = (int) ((juce::int64) n * (x + 1) / r.getWidth());
                if (p.clon->golpes[(size_t) golpeEn(r.getX() + x)].tipo != t) continue;
                const float h = p.clon->audio.getMagnitude(a, juce::jmax(1, b - a)) * 56.0f;
                g.drawVerticalLine(r.getX() + x, r.getCentreY() - h, r.getCentreY() + h + 1);
            }
        }
    }
    void mouseDown(const juce::MouseEvent&) override { arrastrando = false; }
    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (arrastrando || p.clon == nullptr || e.getDistanceFromDragStart() < 6) return;
        for (int t = 0; t < 3; ++t)
        {
            const auto r = carril(t);
            const auto inicio = e.getMouseDownPosition();
            if (inicio.y < r.getY() || inicio.y >= r.getBottom() || inicio.x >= r.getRight()) continue;
            int golpe = -1;
            if (inicio.x >= r.getX())
            {
                golpe = golpeEn(inicio.x);
                if (p.clon->golpes[(size_t) golpe].tipo != t) return;
            }
            arrastrando = true;
            const auto f = exportar(t, golpe);
            if (f.existsAsFile())
                juce::DragAndDropContainer::performExternalDragDropOfFiles({ f.getFullPathName() }, false, this);
        }
    }
    void mouseUp(const juce::MouseEvent& e) override   // clic sin arrastrar: cambia de grupo
    {
        if (p.clon == nullptr || e.mouseWasDraggedSinceMouseDown()) return;
        for (int t = 0; t < 3; ++t)
            if (carril(t).contains(e.getPosition()))
            {
                auto& h = p.clon->golpes[(size_t) golpeEn(e.x)];
                if (h.tipo == t) h.tipo = (t + 1) % 3;
                repaint();
                return;
            }
    }
};

juce::AudioProcessorEditor* Clondrums::createEditor() { return new Editor(*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Clondrums(); }
