-- TRX VC-20 core (T350 S11, S12): the command state machine of the flash chips of the cartridges Final Expansion 3, Vic Flash Plugin and UltiMem.
-- Written for this project (TREX) from the behaviour of VICE's src/flash040core.c (GPL v2 or later); no code of it is used.
-- It holds the chip's state only, not its data: the data is in the DDR2 behind vc20_cartmem. What it asks of the memory is a byte program (old AND new, the memory answers
-- whether the byte took the value) and a fill of $FF over a sector or the chip, done in the background when the erase time has run out. The chip answers a read with the
-- status of its operation (autoselect ids, program error, erase toggle bits) instead of data while it is not in its read state: `ovr` says so, `ovr_q` is the byte.
-- Types (ftype): 00 Am29F040B (512 KB, 64 KB sectors), 01 29F032B with A0/A1 swapped in autoselect (4 MB), 10 Spansion S29GL064N (8 MB, 128 sectors).
-- Times are in CPU cycles of the machine (one per `cena`), VICE's values divided by SPEEDUP (a bench shortens them; the time window of the sector erase (50 cycles)
-- is not divided). Differences from VICE: the erase alarm is a counter; the erase mask holds the 128 sectors of the 8 MB chip (VICE's mask is 8 bytes, 64 sectors, and writes beyond it); the mask is a distributed RAM;
-- a suspend (0xB0) is ignored while the sectors' $FF is on its way to the DDR2; the erase takes effect in the DDR2 over some milliseconds and the chip reports busy until it is there (and the cache is empty again: the caller's fl_busy covers both).
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vc20_flash is
  generic (SPEEDUP : positive := 1);
  port (
    clk      : in  std_logic;
    cena     : in  std_logic;
    rst      : in  std_logic;                        -- the cartridge's reset or power cycle: the chip is in its read state
    ftype    : in  std_logic_vector(1 downto 0);
    ev_rd    : in  std_logic;                        -- the CPU reads the chip in this cycle (with cena)
    ev_wr    : in  std_logic;                        -- the CPU writes the chip (with cena)
    a        : in  std_logic_vector(22 downto 0);
    d        : in  std_logic_vector(7 downto 0);
    ovr      : out std_logic;                        -- the chip answers this read with ovr_q, not with its data
    ovr_q    : out std_logic_vector(7 downto 0);
    sub3     : out std_logic;                        -- the read is the data at address 3 (autoselect of the swapped chip)
    prog_now : out std_logic;                        -- a write now is a byte program: the memory is read for the old value
    prog_ok  : in  std_logic;                        -- new = old AND byte equals the byte
    fl_go    : out std_logic;                        -- one clock: fill $FF over fl_cnt lines of 16 bytes from line fl_line
    fl_line  : out unsigned(19 downto 0);
    fl_cnt   : out unsigned(19 downto 0);
    fl_busy  : in  std_logic;
    fl_done  : out std_logic;                        -- one clock: the fill is complete (the cache is to be emptied)
    mk_go    : out std_logic;                        -- one clock: pieces of 4 KB from mk_piece, mk_cnt of them, are changed
    mk_piece : out unsigned(10 downto 0);
    mk_cnt   : out unsigned(11 downto 0);
    busy     : out std_logic
  );
end entity;

architecture rtl of vc20_flash is
  type st_t is (S_READ, S_MAGIC1, S_MAGIC2, S_AUTO, S_PROG, S_PROGERR, S_EMAGIC1, S_EMAGIC2, S_ESEL, S_CHIP, S_SECT, S_STMO, S_SUSP);
  signal st       : st_t := S_READ;
  signal base_auto : std_logic := '0';
  signal prog_byte : std_logic_vector(7 downto 0) := (others => '0');
  -- the erase mask, one bit per sector of the 8 MB chip (128): a distributed RAM (about four LUTs), not 128 flip-flops with their logic. Cleared by a sweep of 128 clocks
  -- after a reset or an abort (a new erase command needs more than 128 clocks: six writes of a CPU cycle, 28 clocks each).
  type em_t is array (0 to 127) of std_logic;
  signal em       : em_t := (others => '0');
  attribute ram_style : string;
  attribute ram_style of em : signal is "distributed";
  signal em_we, em_wd : std_logic := '0';
  signal em_wa    : unsigned(6 downto 0) := (others => '0');
  signal em_rq    : std_logic;
  signal ea       : unsigned(6 downto 0);
  signal emsw     : unsigned(7 downto 0) := x"80";
  signal ecount   : unsigned(7 downto 0) := (others => '0');
  signal tmr      : unsigned(26 downto 0) := (others => '0');
  signal tmr_on   : std_logic := '0';
  signal cyc      : unsigned(1 downto 0) := (others => '0');
  signal scan     : std_logic := '0';
  signal sc       : unsigned(6 downto 0) := (others => '0');
  signal ers_wait : std_logic := '0';
  signal ers_sec  : std_logic := '0';
  signal fb_q     : std_logic := '0';
  signal m1, m2   : std_logic;
  signal secn     : unsigned(6 downto 0);
  signal tog      : std_logic_vector(7 downto 0);
  signal is_t     : std_logic_vector(2 downto 0);

  function dv (n : natural) return natural is
  begin
    if n / SPEEDUP < 1 then return 1; end if;
    return n / SPEEDUP;
  end function;
  function t_sect (ft : std_logic_vector(1 downto 0)) return unsigned is
  begin
    if ft = "10" then return to_unsigned(dv(500000), 27); end if;
    return to_unsigned(dv(1000000), 27);
  end function;
  function t_chip (ft : std_logic_vector(1 downto 0)) return unsigned is
  begin
    if ft = "00" then return to_unsigned(dv(8000000), 27); end if;
    return to_unsigned(dv(64000000), 27);
  end function;
  constant T_TMO : unsigned(26 downto 0) := to_unsigned(50, 27);
begin
  is_t <= "001" when ftype = "00" else "010" when ftype = "01" else "100";
  m1 <= '1' when (ftype = "00" and a(10 downto 0) = "10101010101") or (ftype = "01" and a(10 downto 0) = "10101010110") or (ftype(1) = '1' and a(11 downto 0) = x"AAA") else '0';
  m2 <= '1' when (ftype = "00" and a(10 downto 0) = "01010101010") or (ftype = "01" and a(10 downto 0) = "01010101001") or (ftype(1) = '1' and a(11 downto 0) = x"555") else '0';
  secn <= "0000" & unsigned(a(18 downto 16)) when ftype = "00" else "0" & unsigned(a(21 downto 16)) when ftype = "01" else unsigned(a(22 downto 16));
  tog <= x"44" when ftype = "01" else x"40";

  -- what a read returns while the chip is not in its read state
  process (st, a, prog_byte, ftype, cyc)
    variable a8 : unsigned(7 downto 0);
    variable s  : unsigned(1 downto 0);
    variable dev : std_logic_vector(7 downto 0);
    variable devaddr : unsigned(7 downto 0);
  begin
    ovr <= '0'; ovr_q <= x"00"; sub3 <= '0';
    a8 := unsigned(a(7 downto 0));
    if ftype = "00" then dev := x"A4"; devaddr := x"01";
    elsif ftype = "01" then dev := x"41"; devaddr := x"01";
    else dev := x"7E"; devaddr := x"02"; end if;
    case st is
      when S_AUTO =>
        s := a8(1 downto 0);
        if ftype = "01" and a8 < 4 then
          case a8(1 downto 0) is
            when "00" => s := "00";
            when "01" => s := "10";
            when "10" => s := "01";
            when others => s := "11";
          end case;
          if s = "00" then ovr <= '1'; ovr_q <= x"01";
          elsif s = "01" then ovr <= '1'; ovr_q <= dev;
          elsif s = "10" then ovr <= '1'; ovr_q <= x"00";
          else sub3 <= '1'; end if;
        else
          if a8 = 0 then ovr <= '1'; ovr_q <= x"01";
          elsif a8 = devaddr then ovr <= '1'; ovr_q <= dev;
          elsif a8 = 2 then ovr <= '1'; ovr_q <= x"00"; end if;
        end if;
      when S_PROGERR =>
        ovr <= '1';
        ovr_q <= ((prog_byte xor x"80") and x"80") or ('0' & cyc(1) & "000000") or x"20";
      when S_STMO =>
        ovr <= '1'; ovr_q <= prog_byte;
      when S_SECT | S_CHIP | S_SUSP =>
        ovr <= '1'; ovr_q <= prog_byte or x"08";
      when others => null;
    end case;
  end process;

  ea <= sc when scan = '1' else secn;
  em_rq <= em(to_integer(ea));
  process (clk)
  begin
    if rising_edge(clk) then
      if em_we = '1' then em(to_integer(em_wa)) <= em_wd; end if;
    end if;
  end process;

  prog_now <= '1' when st = S_PROG else '0';
  busy <= '1' when st = S_STMO or st = S_SECT or st = S_CHIP or st = S_SUSP or ers_wait = '1' else '0';

  process (clk)
    variable base : st_t;
  begin
    if rising_edge(clk) then
      fl_go <= '0'; fl_done <= '0'; mk_go <= '0';
      em_we <= '0';
      if emsw(7) = '0' then em_we <= '1'; em_wd <= '0'; em_wa <= emsw(6 downto 0); emsw <= emsw + 1; end if;
      fb_q <= fl_busy;
      if fb_q = '1' and fl_busy = '0' then fl_done <= '1'; end if;
      if cena = '1' then cyc <= cyc + 1; end if;
      if base_auto = '1' then base := S_AUTO; else base := S_READ; end if;

      if rst = '1' then
        st <= S_READ; base_auto <= '0'; prog_byte <= (others => '0'); emsw <= (others => '0'); ecount <= (others => '0');
        tmr_on <= '0'; scan <= '0';
      else
        -- the end of an erase's fill: the sector's mask bit goes, the next sector's time starts, or the chip is back in its base state
        if ers_wait = '1' and fb_q = '1' and fl_busy = '0' then
          ers_wait <= '0';
          if ers_sec = '1' then
            if st = S_SECT then
              if ecount /= 0 then tmr <= t_sect(ftype); tmr_on <= '1'; else st <= base; end if;
            end if;
          else
            if st = S_CHIP then st <= base; end if;
          end if;
        end if;

        -- the scan for the lowest sector left in the mask (one clock per sector)
        if scan = '1' then
          if em_rq = '1' then
            scan <= '0';
            em_we <= '1'; em_wd <= '0'; em_wa <= sc;
            ecount <= ecount - 1;
            fl_go <= '1'; fl_line <= shift_left(resize(sc, 20), 12);
            fl_cnt <= to_unsigned(4096, 20);
            mk_go <= '1'; mk_piece <= shift_left(resize(sc, 11), 4); mk_cnt <= to_unsigned(16, 12);
            ers_wait <= '1'; ers_sec <= '1';
          else
            sc <= sc + 1;
          end if;
        end if;

        if cena = '1' then
          if tmr_on = '1' then
            if tmr = 0 then
              tmr_on <= '0';
              case st is
                when S_STMO => st <= S_SECT; tmr <= t_sect(ftype); tmr_on <= '1';
                when S_SECT => scan <= '1'; sc <= (others => '0');
                when S_CHIP =>
                  fl_go <= '1'; fl_line <= (others => '0'); ers_wait <= '1'; ers_sec <= '0';
                  mk_go <= '1'; mk_piece <= (others => '0');
                  if ftype = "00" then fl_cnt <= to_unsigned(32768, 20); mk_cnt <= to_unsigned(128, 12);
                  elsif ftype = "01" then fl_cnt <= to_unsigned(262144, 20); mk_cnt <= to_unsigned(1024, 12);
                  else fl_cnt <= to_unsigned(524288, 20); mk_cnt <= to_unsigned(2048, 12); end if;
                when others => null;
              end case;
            else
              tmr <= tmr - 1;
            end if;
          end if;

          if ev_rd = '1' then
            if st = S_SECT or st = S_CHIP or st = S_STMO or st = S_SUSP then
              prog_byte <= prog_byte xor tog;
            end if;
          end if;

          if ev_wr = '1' then
            case st is
              when S_READ =>
                if m1 = '1' and d = x"AA" then st <= S_MAGIC1; end if;
              when S_MAGIC1 =>
                if m2 = '1' and d = x"55" then st <= S_MAGIC2; else st <= base; end if;
              when S_MAGIC2 =>
                if m1 = '1' then
                  case d is
                    when x"90" => st <= S_AUTO; base_auto <= '1';
                    when x"F0" => st <= S_READ; base_auto <= '0';
                    when x"A0" => st <= S_PROG;
                    when x"80" => st <= S_EMAGIC1;
                    when others => st <= base;
                  end case;
                else
                  st <= base;
                end if;
              when S_PROG =>
                prog_byte <= d;
                mk_go <= '1'; mk_piece <= unsigned(a(22 downto 12)); mk_cnt <= to_unsigned(1, 12);
                if prog_ok = '1' then st <= base; else st <= S_PROGERR; end if;
              when S_EMAGIC1 =>
                if m1 = '1' and d = x"AA" then st <= S_EMAGIC2; else st <= base; end if;
              when S_EMAGIC2 =>
                if m2 = '1' and d = x"55" then st <= S_ESEL; else st <= base; end if;
              when S_ESEL =>
                if m1 = '1' and d = x"10" then
                  st <= S_CHIP; prog_byte <= (others => '0'); tmr <= t_chip(ftype); tmr_on <= '1';
                elsif d = x"30" then
                  if em_rq = '0' then em_we <= '1'; em_wd <= '1'; em_wa <= secn; ecount <= ecount + 1; end if;
                  prog_byte <= (others => '0'); st <= S_STMO; tmr <= T_TMO; tmr_on <= '1';
                else
                  st <= base;
                end if;
              when S_STMO =>
                if d = x"30" then
                  if em_rq = '0' then em_we <= '1'; em_wd <= '1'; em_wa <= secn; ecount <= ecount + 1; end if;
                else
                  st <= base; emsw <= (others => '0'); ecount <= (others => '0'); tmr_on <= '0';
                end if;
              when S_SECT =>
                if d = x"B0" and ers_wait = '0' and scan = '0' then st <= S_SUSP; tmr_on <= '0'; end if;
              when S_SUSP =>
                if d = x"30" then st <= S_SECT; tmr <= t_sect(ftype); tmr_on <= '1'; end if;
              when S_PROGERR | S_AUTO =>
                if m1 = '1' and d = x"AA" then st <= S_MAGIC1; end if;
                if d = x"F0" then st <= S_READ; base_auto <= '0'; end if;
              when others => null;
            end case;
          end if;
        end if;
      end if;
    end if;
  end process;
end architecture;
