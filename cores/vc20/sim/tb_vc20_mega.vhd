-- T350 S1-S3: the Mega-Cart in the machine. gen_megatest.py's program walks a script (register writes, reads with the value VICE's megacart.c gives, RAM, battery memory,
-- the reset key, a power cycle of the cartridge) against an image whose bytes name their address (img_byte), served by a model of the host's DDR2 port c_* with
-- the latency of its worst case (mig_arb: cart line max 706 ns with the worst video load; here 100, 350, 700, 800 ns in turn). The bench fails on any mismatch,
-- on a read of the DDR2 outside the image's 2 MB at 0x01000000, and on a run that does not end.
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use work.vc20_megatest_pkg.all;

entity tb_vc20_mega is
end entity;

architecture sim of tb_vc20_mega is
  signal sys_clk, cpu_clk, mclk, ui_clk : std_logic := '0';
  signal sys_rst   : std_logic := '1';
  signal ui_rst    : std_logic := '1';
  signal reset_req : std_logic := '1';
  signal b_req, b_we, b_rom : std_logic := '0';
  signal b_addr  : std_logic_vector(15 downto 0) := (others => '0');
  signal b_wdata : std_logic_vector(7 downto 0) := (others => '0');
  signal port_req, port_rom, port_we : std_logic;
  signal port_addr  : std_logic_vector(15 downto 0);
  signal port_wdata : std_logic_vector(7 downto 0);
  signal win_use, win_rom, win_we : std_logic;
  signal win_addr  : std_logic_vector(15 downto 0);
  signal win_wdata : std_logic_vector(7 downto 0);
  signal dma_req_tgl : std_logic := '0';
  signal dma_done_tgl : std_logic;
  signal dma_addr  : std_logic_vector(15 downto 0) := (others => '0');
  signal dma_rdata : std_logic_vector(7 downto 0);
  signal cw_we, cw_re : std_logic := '0';
  signal cw_addr : std_logic_vector(16 downto 0) := (others => '0');
  signal cw_wdata : std_logic_vector(7 downto 0) := (others => '0');
  signal cw_rdata : std_logic_vector(7 downto 0);
  signal done : boolean := false;
  signal c_addr   : std_logic_vector(26 downto 0);
  signal c_cmd    : std_logic_vector(2 downto 0);
  signal c_en     : std_logic;
  signal c_rdy    : std_logic := '1';
  signal c_rd_data : std_logic_vector(127 downto 0) := (others => '0');
  signal c_rd_valid : std_logic := '0';
  signal ddr_errors : integer := 0;
  signal ddr_lines  : integer := 0;
  signal ddr_maxlat : integer := 0;
begin
  sys_clk <= not sys_clk after 15.859 ns when not done;
  cpu_clk <= not cpu_clk after 5 ns when not done;
  ui_clk  <= not ui_clk after 6.667 ns when not done;
  mclk    <= not mclk after 40.69 ns when not done;
  ui_rst  <= '0' after 200 ns;
  port_req   <= b_req or win_use;
  port_addr  <= b_addr  when b_req = '1' else win_addr;
  port_rom   <= b_rom   when b_req = '1' else win_rom;
  port_we    <= b_we    when b_req = '1' else win_we;
  port_wdata <= b_wdata when b_req = '1' else win_wdata;

  dut : entity work.vc20_core
    port map (
      sys_clk => sys_clk, sys_rst => sys_rst, cpu_clk => cpu_clk, mclk => mclk,
      reset_req => reset_req, halt_req => '0', halted => open,
      keys => (others => '0'), joy1 => "00000", joy2 => "00000", restore => '0',
      iec_atn_i => '1', iec_clk_i => '1', iec_data_i => '1',
      iec_atn_o => open, iec_clk_o => open, iec_data_o => open,
      dma_req_tgl => dma_req_tgl, dma_addr => dma_addr, dma_we => '0', dma_wdata => x"00",
      dma_rom => '0', dma_done_tgl => dma_done_tgl, dma_rdata => dma_rdata, dbg_busy => b_req,
      win_port_use => win_use, win_port_addr => win_addr, win_port_rom => win_rom,
      win_port_we => win_we, win_port_wdata => win_wdata,
      port_req => port_req, port_addr => port_addr, port_rom => port_rom, port_we => port_we,
      port_wdata => port_wdata, ram_rdata => open,
      pix_color => open, pix_x => open, pix_y => open, audio_l => open, audio_r => open,
      cw_we => cw_we, cw_re => cw_re, cw_addr => cw_addr, cw_wdata => cw_wdata, cw_rdata => cw_rdata,
      cw_ack => open, cw_irq => open, px_we => open, px_re => open, px_rdata => x"00",
      px_ev_vsync => '0', px_ev_flip => '0', build => x"00000000", ddr_cal => (others => '0'),
      ui_clk => ui_clk, ui_rst => ui_rst,
      c_addr => c_addr, c_cmd => c_cmd, c_en => c_en, c_rdy => c_rdy, c_rd_data => c_rd_data, c_rd_valid => c_rd_valid);

  -- the host's DDR2 port as a model: one read at a time, answered after a latency from a table (ns), the data from img_byte
  ddr : process (ui_clk)
    type lat_t is array (0 to 3) of integer;
    constant LAT : lat_t := (100, 350, 700, 800);
    variable busy : boolean := false;
    variable cnt, k, waited : integer := 0;
    variable base : integer;
    variable v : std_logic_vector(127 downto 0);
  begin
    if rising_edge(ui_clk) then
      c_rd_valid <= '0';
      if not busy then
        c_rdy <= '1';
        if c_en = '1' and c_rdy = '1' then
          base := to_integer(unsigned(c_addr)) * 2;
          if c_cmd /= "001" or base < 16#01000000# or base >= 16#01200000# or (base mod 16) /= 0 then
            report "FAIL DDR2: access " & integer'image(base) & " cmd " & integer'image(to_integer(unsigned(c_cmd))) & " outside the image" severity error;
            ddr_errors <= ddr_errors + 1;
          end if;
          busy := true; c_rdy <= '0';
          cnt := (LAT(k) * 1000) / 6667 / 2; waited := 0;
          if cnt < 1 then cnt := 1; end if;
          k := (k + 1) mod 4;
        end if;
      else
        waited := waited + 1;
        cnt := cnt - 1;
        if cnt <= 0 then
          for i in 0 to 15 loop
            v(8 * i + 7 downto 8 * i) := img_byte(base - 16#01000000# + i);
          end loop;
          c_rd_data <= v; c_rd_valid <= '1'; busy := false;
          ddr_lines <= ddr_lines + 1;
          if waited * 13 > ddr_maxlat then ddr_maxlat <= waited * 13; end if;
        end if;
      end if;
    end if;
  end process;

  stim : process
    variable fails : integer := 0;
    variable v, w : std_logic_vector(7 downto 0);
    variable t : integer;
    procedure pwrite (rom : std_logic; a : integer; d : std_logic_vector(7 downto 0)) is
    begin
      wait until rising_edge(sys_clk);
      b_req <= '1'; b_we <= '1'; b_rom <= rom;
      b_addr <= std_logic_vector(to_unsigned(a, 16)); b_wdata <= d;
      wait until rising_edge(sys_clk);
      b_req <= '0'; b_we <= '0';
    end procedure;
    procedure cwwrite (a : integer; d : integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_wdata <= std_logic_vector(to_unsigned(d, 8)); cw_we <= '1';
      wait until rising_edge(cpu_clk); cw_we <= '0';
    end procedure;
    procedure cwread (a : integer; r : out integer) is
    begin
      wait until rising_edge(cpu_clk);
      cw_addr <= std_logic_vector(to_unsigned(a, 17)); cw_re <= '1';
      wait until rising_edge(cpu_clk); cw_re <= '0';
      wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk); wait until rising_edge(cpu_clk);
      r := to_integer(unsigned(cw_rdata));
    end procedure;
    procedure dmaread (a : integer; r : out std_logic_vector(7 downto 0)) is
      variable tg : std_logic;
    begin
      tg := dma_done_tgl;
      wait until rising_edge(sys_clk);
      dma_addr <= std_logic_vector(to_unsigned(a, 16));
      dma_req_tgl <= not dma_req_tgl;
      wait until rising_edge(sys_clk) and dma_done_tgl /= tg;
      r := dma_rdata;
    end procedure;
    procedure clear_range (lo, hi : integer) is
    begin
      for a in lo to hi loop pwrite('0', a, x"00"); end loop;
    end procedure;
    variable lo, hi : integer;
    variable miss, hold : integer;
  begin
    wait for 200 ns;
    sys_rst <= '0';
    for i in 0 to 8191 loop pwrite('1', 16#2000# + i, MEGA_KERNAL(i)); end loop;
    cwwrite(16#0A1#, RAM_EXT);          -- the memory expansion as the app writes it
    cwwrite(16#0D1#, CART_TYPE);        -- type: 1 Mega-Cart, 0 a plain image
    cwwrite(16#0D2#, CART_MAP);
    cwwrite(16#0D0#, 3);                -- present, power cycle (the app leaves the bit set for microseconds, the bench for a few sys_clk)
    wait for 1 us;
    cwwrite(16#0D0#, 1);
    wait for 2 us;
    reset_req <= '0';
    for poll in 0 to 4000 loop
      wait for 50 us;
      dmaread(16#02FC#, v);
      if v = x"01" then                 -- the reset key
        reset_req <= '1'; wait for 2 us; reset_req <= '0'; wait for 600 us;
      elsif v = x"03" then              -- the cartridge out and in, the RAM windows cleared by the app
        reset_req <= '1';
        cwwrite(16#0D0#, 0); cwwrite(16#0D0#, 3); wait for 1 us; cwwrite(16#0D0#, 1);
        clear_range(16#2000#, 16#7FFF#); clear_range(16#A000#, 16#BFFF#); clear_range(16#0400#, 16#0FFF#); clear_range(16#9800#, 16#9FFF#);
        wait for 2 us; reset_req <= '0'; wait for 600 us;
      elsif v = x"02" then
        exit;
      end if;
    end loop;
    dmaread(16#02FC#, v);
    if v /= x"02" then report "FAIL: the program did not end" severity error; fails := fails + 1; end if;
    dmaread(16#02F4#, v); dmaread(16#02F5#, w);
    t := to_integer(unsigned(w)) * 256 + to_integer(unsigned(v));
    if t /= MEGA_READS then
      report "FAIL: " & integer'image(t) & " reads done, " & integer'image(MEGA_READS) & " expected" severity error; fails := fails + 1;
    end if;
    dmaread(16#02F8#, v);
    if v /= x"00" then
      report "FAIL: " & integer'image(to_integer(unsigned(v))) & " reads differ from the model" severity error; fails := fails + 1;
      dmaread(16#02F0#, v); dmaread(16#02F1#, w);
      report "first: got " & integer'image(to_integer(unsigned(v))) & " expected " & integer'image(to_integer(unsigned(w))) severity error;
      dmaread(16#02F2#, v); dmaread(16#02F3#, w);
      report "first at " & integer'image(to_integer(unsigned(w)) * 256 + to_integer(unsigned(v))) severity error;
    end if;
    if ddr_errors /= 0 then fails := fails + 1; end if;
    cwread(16#0D4#, lo); cwread(16#0D5#, hi); miss := hi * 256 + lo;
    cwread(16#0D6#, lo); cwread(16#0D7#, hi); hold := hi * 256 + lo;
    report "ok   " & integer'image(MEGA_READS) & " reads, " & integer'image(ddr_lines) & " lines fetched (" & integer'image(miss) & " counted), held " & integer'image(hold * 256) &
           " clocks, DDR2 model latency up to " & integer'image(ddr_maxlat) & " ns";
    if fails = 0 then report "PASS tb_vc20_mega"; else report "FAILED tb_vc20_mega: " & integer'image(fails) severity error; end if;
    done <= true;
    wait;
  end process;
end architecture;
